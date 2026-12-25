# HologramD3D11 - developer reference

HologramD3D11 is a Windows x64 Rainmeter plugin for displaying local 3D models in a transparent DirectComposition overlay. A Win32 settings panel controls the model, camera, animation, lighting, graphics and utilities. The presentation window follows the skin and rests when the scene settles.

## Build and run

Use CMake 3.24 or newer, Visual Studio with MSVC x64, and a Windows SDK containing FXC. The verified build uses Visual Studio 18, MSVC 19.52, SDK 10.0.26100.0, and Rainmeter 4.5.28.3936 x64.

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Release
./tools/New-TestProfile.ps1 -Destination ./build/rainmeter-demo -Demo
.\build\rainmeter-demo\Rainmeter.exe
```

The plugin is at `build/Release/HologramD3D11.dll`. The profile script copies Rainmeter from `C:/Soft/Rainmeter` by default. Pass `-Source` to use another x64 copy and use a fresh destination for each profile. Copy the `skin/HologramD3D11` folder to Rainmeter's Skins directory to install both configs.

| Rainmeter config | Purpose |
| --- | --- |
| `HologramD3D11\HologramD3D11.ini` | Owns the model, renderer and viewer settings file. |
| `HologramD3D11\Settings\HologramD3D11Settings.ini` | Owns the native settings panel and its Rainmeter window position. Drag the panel by its header. |

Load or unload the two configs independently in Rainmeter Manage. Unloading the settings skin leaves the model and its current playback on screen. When the render skin is unloaded, the panel remains open and reconnects when the renderer is loaded again. Closing the panel unloads the settings skin. The Animation tab appears for models with playable clips. Use `-Settings` with `New-TestProfile.ps1` to open both skins at startup.

**Shift + left drag** orbits the model. **Ctrl + left drag** moves its window and **Ctrl + wheel** resizes it around the pointer. Start these gestures on the model. Classic uses the original scene silhouette, including the spaces between glyphs. Ordinary input and modified clicks outside the silhouette reach the window underneath. Hit testing uses a bounded alpha mask from the rendered scene. During motion the mask is refreshed up to 24 times per second while a modifier is held.

**Camera в†’ Window size** sets the reference length. During orbit the camera keeps a constant distance and pixel scale. The transparent window and composition buffer cover the entire orbit at a fixed screen center. The inner 3D surface fits the projected rest-pose box, expands during drag and damping, and covers a full turn during spin. Standard ASCII keeps the full grid to prevent rearranging strokes when motion starts. Classic anchors glyphs to the original window origin. The transparent margins do not catch input. The bounding box excludes animated excursions. **Utilities в†’ Model placement** restores the original window size and position. **Utilities в†’ Interface в†’ Panel size** uses в€’ and + in steps of five percentage points (60вЂ“150%). Rainmeter stores the two positions separately.

## Settings and commands

The Model tab opens a local file or scans a catalog folder on demand. The default folder is the skin's `@Resources/models`. The file picker accepts Unicode paths. The catalog displays top-level supported files and keeps their full paths. You can point it at another folder without moving your models.

**Blender live preview.** Open a trusted local `.blend` file in the Model tab or set it as the render skin's Model. Edit the same file in Blender and save with Ctrl+S. The plugin exports a temporary GLB in a hidden Blender process and replaces the scene after successful upload. The saved selection points to the original project. Closing the settings skin keeps updates running. A failed save leaves the previous frame available. Saving again retries the conversion.

The viewer checks the selected project every 300 ms and waits 350 ms for writes to settle. Changes to linked files alone require saving the project again or using Load. Blender must be available to Rainmeter through PATH or BlenderPath. Blender 5.2.5 LTS was tested. Only use projects and linked assets you trust. See [Blender export limits](formats.md#blender-projects) for material and animation details.

The Animation tab selects clips from the active model. Clip changes reuse its buffers and textures. Model includes textured, solid, wireframe, points and ASCII modes, vertex colors and display color. Choose **Model в†’ ASCII** for two styles.

Both styles use textures with Vertex color off. With Vertex color on, both use Solid and Unlit, multiplying Model color by the mesh vertex tint (white when absent). The Light selection is preserved when leaving this mode.

**Glyph background** stores an independent preference for each style. Transparent gaps inside the model still accept Shift and Ctrl gestures.

- **Standard** uses directional strokes with a background by default. The material supplies the cell hue. Strokes modulate brightness without adding a color cast.
- **Classic** preserves the original 6Г—8 glyphs with transparent gaps by default. The original 6Г—8 cell scales evenly at 8, 16, 24 and 32 px.

Both styles store a separate height from 2 to 32 composition pixels. A 2Г—2 cell is the smallest supported mark and gap. Below the original grid height, thin features are combined and glyphs lose detail. **Model в†’ ASCII в†’ Pixel-perfect** snaps the effective height to whole bitmap multiples. The four stops are 7, 14, 21 and 28 px in Standard, or 8, 16, 24 and 32 px in Classic. Turning it off restores the requested size unless the slider was moved. Pixel alignment applies to the composition buffer, which can be stretched by Windows beyond the 4096 px output limit.

**Font** selects Original (the existing mode-specific design), Terminal (thin monospaced marks), Arcade (heavy squared strokes) or Dots (a point matrix). Each mode remembers its own font and Pixel-perfect state. All four faces are built in. Small sizes compress strokes, so use at least 7 or 8 px to see each design clearly.

Standard averages the rendered scene directly in each cell. Flat surfaces use a brightness ramp. At edges, the local brightness and coverage gradient determine the glyph direction. At 2 px, dense marks keep one quadrant clear for the background. The original 5Г—7 cells use 32 directional stroke choices and ten density symbols adapted from [living-ascii](https://github.com/yusen-dev/living-ascii/tree/510bd644e88d37a40a0143e8c926ad989f60da32). Classic uses its own per-cell shader. All styles follow model playback and camera changes. ASCII has no independent animation. With on-demand rendering, a settled scene stops presenting.

**Camera в†’ Spin** has a nonlinear в€’32 to +32 В°/s slider. The smallest arrow step is 0.01 В°/s near zero, increasing to 0.05, 0.2 and 0.5 В°/s beyond 0.2, 1 and 5 В°/s respectively. Drag through zero to reverse. The INI and Spin command preserve their existing В±720 В°/s range.

Camera controls projection, FOV, XYZ orientation, window size, damping and auto-spin. Light offers Diffuse, Unlit and PBR, three independently configurable lights, material culling, a PBR gloss override and local environments. Each light and the environment can be set from 0Г— to 3Г—. Textured PBR preserves authored emissive color, texture and strength even at zero Bloom. Bloom (Glow) controls the additional halo from 0Г— to 3Г—. Bloom spread scales the blur radius from 0.25Г— to 3Г—. Press the quality button to cycle through Low, Medium and High (1/8, 1/4 and 1/2 scene dimensions with 5, 9 and 17 taps per axis). Low may miss small highlights. Solid intentionally omits the material emission. Textured ASCII incorporates the halo inside the model silhouette. Classic samples the halo over each cell before choosing and coloring the glyph, keeping gaps transparent. An authored MToon material keeps its MToon path where applicable. Utilities offers diagnostics, reset, English and Russian UI labels, accent color, opacity, panel size and larger text.

**Graphics в†’ FPS limit** ranges from 0 (freeze automatic motion, still redraw edits) through 1вЂ“144 fps to в€ћ (display synchronized without a software cap). Dragging within two steps of 30 or 60 snaps to the mark. Arrow keys select single steps. The saved field uses 145 for a still frame and 0 for в€ћ to preserve existing settings. INI and commands retain 0 for в€ћ.

**Graphics в†’ GPU** selects the hardware adapter for this renderer. Auto uses the Windows D3D11 default. The Active line reports the actual device. Changing GPU rebuilds the composition and graphics resources on the render thread using the retained model and environment. The window can briefly clear during the switch. If the selected adapter is absent or initialization fails, the renderer attempts the Windows default and shows Fallback. Choose Auto to clear the saved preference. Refresh the render skin to enumerate newly connected adapters.

Graphics also provides render scale, filtering, on-demand rendering and antialiasing. Render scale runs from 0.25Г— to 3Г—. Below 1Г— it reduces both the scene and composition buffers except in ASCII, where the glyph pass stays at desktop resolution up to the 4096 px limit. Adaptive scaling changes only the 3D scene. Above 1Г— the renderer averages linear premultiplied color and coverage over each output pixel before tone mapping. The composition buffer stays at window resolution. The Scene readout shows the actual dimensions after the 4096 px per-axis limit and the 192 MiB scene and AA surface budget. Swap-chain buffers, model and environment allocations are separate.

SSAA doubles the requested scene width and height before applying these limits. CMAA2 processes the scene in place using the Intel reference compute stages, with FXAA fallback when typed stores are unavailable. FXAA filters edges at output resolution. TAA uses eight jittered samples and neighborhood-clamped history with reduced history weight during motion. It resets history on scene changes. TAA does not use per-pixel motion vectors and may soften animation or rapid rotation. A saved MSAA selection migrates to FXAA.

SMAA 1x detects contrast in color and alpha, calculates directional blend weights and filters linear premultiplied RGBA. Progressive SSAA averages a 4Г—4 grid of jittered samples after movement stops. During movement it renders a single unjittered sample. With on-demand rendering enabled it stops after sixteen samples.

**Adaptive resolution** is off by default. During animation, auto-spin and orbit it uses 65% of the requested scale clamped to 0.25вЂ“0.85Г—, temporarily replacing spatial SSAA with FXAA. It restores the requested quality at rest. Small scenes up to 768 pixels on the longest internal edge can use simplified triangle indices. The GPU picking mask is copied and polled asynchronously.

**Automatic pause behind other windows** applies to each renderer independently. While animation, spin or continuous drawing is enabled, it checks coverage every 300 ms. A maximized or borderless application above the widget qualifies when its frame covers the work area on every monitor touched by the overlay. This includes the title bar and excludes the taskbar and offscreen margins. A floating tool such as Task Manager can take focus without interrupting the pause. The presentation window follows the Rainmeter anchor in Z-order, so a widget set to stay on top continues drawing while visible.

Ordinary opaque windows can also suspend drawing by jointly covering the entire canvas. The detector skips click-through, cloaked and known translucent windows and excludes layered or no-redirection tool windows. The renderer freezes both playback and auto-spin even with On-demand off. When uncovered, it resumes from the same time and angle, respecting manual Pause and the saved controls. Other skins keep running. This feature is independent of Rainmeter Game Mode.

| INI option | Default | Meaning |
| --- | --- | --- |
| `Model`, `Clip` | Empty | Initial model and clip name or zero-based index. An empty clip selects the first clip. |
| `BlenderPath` | Empty | Optional full path to a local `blender.exe`. Defaults to PATH. Refresh the render skin after changing it. |
| `ModelsPath` | `@Resources/models` | Initial catalog folder. |
| `SettingsFile` | `HologramD3D11.settings` | Per-skin settings file. Relative paths resolve from the skin folder. |
| `OverlayX`, `OverlayY` | `0` | Offset from the render skin's anchor, in 96-DPI units. |
| `OverlayWidth`, `OverlayHeight` | `360` | Initial width and height in 96-DPI units. |
| `Interactive`, `Play`, `Spin` | `0`, `1`, `0` | Start in orbit mode, play animation, or set auto-spin in degrees per second. |
| `FrameRate`, `Unlit`, `Probe` | `60`, `0`, `1` | Active frame cap (1вЂ“144, 0 follows the display), unlit shading, and the standalone alpha probe for a fresh profile with no settings file and an empty `Model`. A restored or configured model loads directly. |
| `Diagnostics` | Empty | Optional append-only render trace path. |

The settings skin uses `Role=Settings`, `TargetConfig=HologramD3D11` and `TargetMeasure=Hologram`. Point these at the matching render measure if the configs are renamed or duplicated. `OpenOnLoad=1` opens the panel with its skin. The renderer's `SettingsConfig` option defaults to the `Settings` subconfig under its own config and selects the companion for the existing `Settings` command.

Settings are loaded and saved on a worker. Saves debounce for 350 ms and use an atomic replacement. The versioned file is UTF-16LE with a BOM. Version 13 adds a per-skin hardware preference using PCI vendor, device, subsystem and revision IDs plus the occurrence among identical cards. Identical devices may change order. Older settings open in Auto and retain their visual options. Version 12 introduced per-mode font and Pixel-perfect preferences. Existing profiles start with Original and Pixel-perfect off. Older profiles use the original background defaults. An active selection saved as ASCII Solid opens in Standard with Vertex color enabled. An unchanged set of seeded INI options restores the saved viewer state after refresh or restart. Changing any seeded visual option, model, clip or `ModelsPath` starts the viewer from the new INI defaults. `OverlayX`, `OverlayY` and `Diagnostics` apply directly from the INI. An invalid settings file falls back to the INI seed. Utilities reset restores camera, lighting and graphics while retaining the loaded model and playback selection.

Use Rainmeter `!CommandMeasure Hologram` with these commands.

- `Settings`, `Load <path>`, `Catalog <folder>`, `RefreshCatalog`, `Show`, `Hide`
- `Input orbit` and `Input pass` enable or disable Shift-orbit. `ResetOrbit`, `WindowSize <long side>` and `Spin <degrees/sec>` control the model.
- Legacy `Frame` and `Resize <width> <height>` remain available. `Resize` sets explicit dimensions until `WindowSize` is used again.
- `Clip <name or index>`, `Play`, `Pause`, `Rest`, `Speed <multiplier>`
- `Shading <0|1|2>` for legacy, unlit and PBR, and `Environment <None|Studio|path>`
- `Lights <exposureEV> <IBL intensity> <follow camera 0|1> <key intensity> <key RGB> <fill intensity> <fill RGB> <rim intensity> <rim RGB>`
- `Graphics <mode 0вЂ“4> <fps> <scale percent 25вЂ“300> <nearest 0|1> <AA 0|1> <edge px> <point px> <RGB>`
- `Adaptive <0|1>` and `Glow <0вЂ“3>`
- `Bloom <intensity 0вЂ“3> <spread 0.25вЂ“3> <quality 0|1|2>` for Low, Medium or High.
- `Ascii <height> <mode 0|1|2> <vertex color 0|1>` selects Standard (0) or Classic (2). The legacy value 1 aliases Standard. For both styles the last argument selects textures (0) or unlit solid color with vertex tint (1). For example, `Ascii 8 2 1` sets Classic to 8 px with Vertex color. The previous four- and five-argument forms still accept density and optional speed before the mode. These values are ignored.
- `GPU 0` selects Auto. Positive numbers follow the hardware choices in the Graphics dropdown. `Diagnostics` logs the active adapter and available indices.
- `FrameRate <fps>`, `OnDemand <0|1>`, `ResetSettings`, `ResetPlacement`, `PanelText <0|1>`, `Diagnostics`
- `Antialiasing <Off|SSAA|CMAA2|FXAA|TAA|SMAA|Progressive>`. The original `Graphics` antialiasing flag still selects Off or SSAA.

Supply RGB as six hexadecimal digits. Display modes 0вЂ“4 are Textured, Solid, Wireframe, Points and ASCII. Paths can contain spaces. A failed file or environment replacement leaves the current scene available.

## Model and environment formats

See [format support](formats.md) and [stage 2 verification](stage2-verification.md). Historical stage 1 results are in [verification.md](verification.md).

Run the Python integration checks on an interactive Windows desktop with Python 3 and `psutil`. The scripts generate report files in the disposable profile. Use a fresh profile for each invocation.

```powershell
./tools/New-TestProfile.ps1 -Destination ./build/panel-check
python tests/probe.py ./build/panel-check --panel
./tools/New-TestProfile.ps1 -Destination ./build/ascii-check
python tests/probe.py ./build/ascii-check --effects
./tools/New-TestProfile.ps1 -Destination ./build/orbit-check
python tests/probe.py ./build/orbit-check --orbit
./build/Release/HologramAssetsTest.exe
./tools/New-TestProfile.ps1 -Destination ./build/transparency-check
python tests/transparency.py ./build/transparency-check
./tools/New-TestProfile.ps1 -Destination ./build/placement-check
python tests/click_target.py ./build/placement-check --placement --classic
python tests/benchmark.py ./build/stage2-comparison --variants stage1 native --rounds 2 --seconds 6
```

The comparison expects the preserved stage 1 DLL at `build/stage1/HologramD3D11.dll`. Additional check modes are `--models`, `--formats`, `--lighting`, `--avatars` and `--soak`. Pass local model paths to `--references` to check first visible frames and sample Rainmeter private memory during each import.

## Dependencies and fixtures

The original directional glyphs adapt MIT-licensed work by Yusen. Redistribute [the attribution and license](../vendor/living-ascii/LICENSE) with the DLL. CMake copies it into the build directory as `living-ascii-LICENSE.txt`.

The build includes cgltf v1.15 under MIT, ufbx v0.21.3 under its MIT option, TinyEXR v1.0.13 under BSD-3-Clause with its vendored public-domain miniz, and the Intel CMAA2 reference shader under Apache-2.0. See the licenses under `vendor`. The bundled Rainmeter SDK snapshot contains the GPL-2.0-or-later API header and x64 import library. Direct3D, DirectComposition, WIC and the native file picker are Windows components. [CMAA2 source revision](https://github.com/GameTechDev/CMAA2/tree/071c6b0857559f4e36f614362e6d2aab1b61938a)

SMAA uses the MIT-licensed reference shader and lookup textures with a custom RGBA edge pass. Mesh LOD generation uses the MIT-licensed meshoptimizer 1.1 simplifier. Their licenses are in `vendor/smaa/LICENSE.txt` and `vendor/meshoptimizer/LICENSE.md`. [SMAA revision](https://github.com/iryoku/smaa/tree/71c806a838bdd7d517df19192a20f0c61b3ca29d) В· [meshoptimizer revision](https://github.com/zeux/meshoptimizer/tree/dc9d09ed83e1004aef47a1c3c597e0ec64848a37)

Run `python tools/generate_fixtures.py` for the text-based generator and image fixtures. Pillow is only needed to regenerate the JPEG. Run `blender --background --factory-startup --disable-autoexec --python tools/generate_fbx.py` to regenerate the two FBX files after creating the main fixtures. The checked-in fixtures are original and redistributable under CC0 1.0. The optional local compatibility test reads independently provided assets and keeps them outside the deliverable.

## Release packaging and smoke test

Build the Release configuration, then package the runtime files and dependency licenses (the test fixtures are deliberately excluded):

```powershell
python tools/build_release.py --version 2.0.0 --author "Sol 6.2 and sharaj00"
python tests/release_smoke.py build/releases/HologramD3D11-2.0.0-x64.rmskin build/release-smoke --extract-only
```

The smoke test checks that the official Skin Installer accepts the package, verifies the extracted payload and starts a disposable profile with the bundled Bunny model. Remove `--extract-only` to test the actual installation and automatic skin activation; this requires all other Rainmeter instances to be closed. The test refuses to install while another instance is active. The regular development profiles continue to use the original TexturedPrism fixture; pass `-Demo` to use the release model instead.
