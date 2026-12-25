# Stage 2 verification

The Release x64 DLL and sample were tested in fresh Rainmeter 4.5.28.3936 profiles on Windows 11 build 26300.9974. The desktop used one 2560×1440 display at approximately 60 Hz and 144 DPI. Both HologramWebView trees and the live Rainmeter installation served as read-only references. The current WebView project scanner already sends the FileView Update command and its loader rejects stale generations.

| Milestone | Retained build | Verified behavior |
| --- | --- | --- |
| 2.1 | [Native settings DLL](../build/milestone-2.1/HologramD3D11.dll) | Pass-through panel access, Tab and Escape, Unicode catalog and folder changes, deletion of the last entry, clip changes after a failed load, model/clip/size restoration, reset. |
| 2.2 | [Core formats DLL](../build/milestone-2.2/HologramD3D11.dll) | Visible external-file and data-URI glTF, two-material textured OBJ, plain OBJ and ASCII/binary STL. Missing, escaping and network dependencies preserved the previous scene. |
| 2.3 | [PBR and environment DLL](../build/milestone-2.3/HologramD3D11.dll) | Bound-map scalar factors affected output. Studio, HDR, EXR, PNG and JPEG yielded visible IBL changes. Failed and superseded environment changes preserved the active environment. All four display modes rendered. |
| 2.4 | [Release DLL](../build/Release/HologramD3D11.dll) | Generated FBX assets tested external and embedded textures, two materials, skinning and playback. Generated VRM 0.x/1.0 avatars tested skinning, playback, sparse default morphs, textured MToon, outlines, direct light response, cutout and blending. |

The two-skin run used Normal and Stay topmost windows with separate settings files. It cycled refresh and hide/show five times while a second skin requested a 250,000-triangle STL, restarted both skins, cancelled an open Win32 file picker during unload, and verified that the last unload freed both overlays and unmapped the DLL. [Two-skin evidence](../build/stage2-soak-163442587/probe-result.json)

The desktop click run injected one standard Win32 input click through a visible pass-through overlay. A different process received the actual mouse-up at (451,452), within the overlay's 540×540 window. This check is separate from tests using `WindowFromPoint` and direct window messages. The Windows Computer Use helper failed to initialize with `os error 3`; the isolated receiver test used `SendInput`. [Click evidence](../build/stage2-click-163539202/desktop-click-result.json)

The two FBX files from the WebView baseline, `fury.fbx` and `miku.fbx`, produced changed desktop pixels after one successful present in a paused scene. The native renderer also displayed two locally supplied VRM reference avatars, including `neco arc_V1.vrm`, after enabling authored texture transforms. These assets were read from the reference installation and are outside the deliverable. [Reference compatibility results](../build/stage2-reference-163758720/probe-result.json)

The release uses 2× supersampling. A multisample-target prototype intermittently appeared over a black background during transparent recomposition on this setup. With supersampling enabled, two overlapping half-transparent materials displayed RGB (157,7,127) over a dark backdrop and (211,61,181) over a light backdrop. The sampled pixels outside the objects matched both backgrounds.

One active display was available. Mixed-monitor DPI, Rainmeter On desktop mode behind other applications, sleep/resume and real device loss remain outside the verified cases. The native MToon implementation covers the tested subset. The format matrix records the features that still need implementation or parity work.

## Matched performance

The matched runs used the same generated prism GLB, 540×540 physical buffer, unlit shading, 60 FPS target, and fixed warm-up and sampling windows. Sampled CPU is the share of one logical CPU. Private memory is for the isolated Rainmeter process. GPU utilization is the whole NVIDIA adapter. The test did not attribute GPU engine use by process. The first-visible measurement samples the desktop crop with a controlled neutral backdrop. Cold means first launch of each test profile, with shared OS and driver caches. Warm means the second launch of that profile.

| Workload | Cold / warm visible frame | Idle CPU | Idle private MiB | Motion CPU | Successful present p50 / p95 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Stage 1, Unlit | 0.62 / 0.41 s | 0.00–0.26% | 157.0–157.9 | 5.21–8.85% | 16.66 / 17.27–17.30 ms |
| Stage 2, Unlit | 0.62 / 0.44 s | 0.26% | 162.8–163.4 | 5.73–6.25% | 16.66–16.67 / 17.31–17.42 ms |

Both builds had zero idle presents, 360 successful presents in each six-second motion interval, and no would-block results. The idle NVIDIA readings were 0% in each sample and the dominant motion reading was 7%. A separate desktop sample pass measured 16.65/17.39 ms p50/p95 for Stage 1 and 16.65/17.36 ms for Stage 2. Desktop sampling observes updates through GDI. It cannot provide per-swap-chain ETW attribution. [Matched release comparison](../build/stage2-release-comparison-163758720/summary.json), [desktop pacing samples](../build/stage2-pacing-162936605/summary.json)

The separate PBR runs used the same map-bearing PBR material for procedural Studio and the Radiance HDR file, with the matched viewport and motion target. Environment resources were prepared before the sampled idle and motion intervals.

| PBR workload | Initial model present | Idle CPU | Idle private MiB | Motion CPU | Successful present p50 / p95 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Studio | 0.59 s | 0.00% | 165.7 | 9.11% | 16.68 / 17.17 ms |
| Radiance HDR | 0.72 s | 0.00% | 168.0 | 9.11% | 16.68 / 17.18 ms |

Both PBR cases issued zero idle presents and 360 successful motion presents. The model timing in this table marks the initial submission before the environment measurement phase. The whole-adapter utilization was 0% in each idle sample and approximately 7% during motion. [Studio and HDR runs](../build/stage2-final-lighting-164048275/summary.json)

The build under test uses the same scene rendering path as the release. A final settings update preserved fallback messages when opening the panel and separated early control changes from model selection. GPU allocation estimates now account for the exact mip dimensions.

The final Release x64 DLL SHA-256 is `DF14ACD06297C9E05990A3034E467E57CCD0A28BE9DBAC6BEC01B468D04DDF7D`. The stage 2.4 checkpoint and an independent CMake build both produced this hash.

The final DLL passed eight isolated profiles for [composition and input](../build/stage2-release-check-probe-164510389/probe-result.json), [model lifecycle](../build/stage2-release-check-models-164510389/probe-result.json), [settings](../build/stage2-release-check-panel-164510389/probe-result.json), [core formats](../build/stage2-release-check-formats-164510389/probe-result.json), [lighting and display modes](../build/stage2-release-check-lighting-164510389/probe-result.json), [FBX and VRM](../build/stage2-release-check-avatars-164510389/probe-result.json), [two skins and picker shutdown](../build/stage2-release-check-soak-164510389/probe-result.json) and [INI precedence and corruption fallback](../build/stage2-release-check-ini-policy-164510389/probe-result.json). The display-mode test used a colored, skinned model in addition to the static PBR fixture.

## Large model library

The expanded importer displayed all 14 files from the local HologramWebView catalog in a disposable Rainmeter profile. All 14 changed the desktop crop and recorded one successful presentation with playback paused. This includes the six files that previously exceeded input size or joint limits and Rossi.fbx, which has 514 bone clusters plus the fallback binding. The maximum sampled Rainmeter private memory was 848 MiB while opening Routine_T5.fbx. The largest sampled settled value across this library run was 441 MiB. These are whole-process samples and do not measure video memory. [Library results](../build/library-release-174810419/probe-result.json)

A generated ribbon using joint index 1,023 rendered and played a clip. A skin with 1,025 joints and a 384 MiB + 1 byte FBX were rejected. Routine_T5.fbx played its second clip. Six successive loads alternating Routine_T5.fbx and Android_2B_V2.fbx settled between 362 and 469 MiB of private memory, then fell to 182 MiB after loading Bunny.stl. The paused light scene issued no further presents. [Limit and replacement results](../build/library-limits-174925470/limit-result.json)

The installed Rainmeter executable loaded the DLL from its Plugins directory in a separate settings profile. The installed skin displayed the sample GLB and enumerated the 14 reference models. On this machine, the default Rainmeter profile exited with `0xE0434352` before activating HologramD3D11. The separate profile supports live testing with the installed files and leaves the default profile intact. [Installed smoke check](../build/library-release-174810419/installed-smoke-result.json)

## Separate settings and placement

The native settings panel opens independently of the model window. The panel test covered keyboard navigation and Escape, Unicode catalog updates, saving settings, and teardown. The new appearance and contextual Animation tab were checked with the 14-entry reference catalog. The fit check sampled the visible model with transparent margins in portrait and landscape buffers. Continuous rendering issued frames at display pacing, and on-demand mode returned to zero presents when settled. [Menu and framing checks](../build/viewer-verified-190753605/menu-result.json)

Win32 SendInput moved and resized the render window from 540×540 to 605×605 at 144 DPI. The cursor stayed anchored during scaling, pass-through resumed when Ctrl was released, and the window placement survived a restart. Moving the settings panel and hiding the model independently also passed. A final message-level check migrated settings written by the preceding DLL and verified drag and resize with a non-square viewport. [Desktop input result](../build/viewer-gesture-live-185958527/placement-result.json) and [migration check](../build/viewer-compat-190936993/migration-result.json)

The installation check loaded the updated DLL from the live Plugins directory with an isolated settings profile and verified the panel, overlay and 14 catalog entries. The installed skin's viewer options and saved settings were preserved when updating its default launcher meters. [Installed DLL check](../build/viewer-compat-190936993/installed-result.json)

## Independent Rainmeter configs

The renderer and settings panel now have separate Rainmeter owners. The integration checks moved each skin separately, persisted a panel move across restart, unloaded settings during animation, and unloaded and reactivated the renderer with settings still open. Reopening settings reused the active model. The two-renderer soak also verified that closing the settings skin cancels its pending file picker while both renderers remain active. [Lifecycle and placement](../build/split-verified-192410590-panel/probe-result.json) and [multi-skin soak](../build/split-verified-192410590-soak/probe-result.json)

The installed Rainmeter executable and DLL passed a separate profile with both installed skin configs, the reference catalog, independent settings hide/show and settings unload. The deployment retained the existing viewer options, saved settings and default Rainmeter profile. [Installed check](../build/split-verified-192410590-panel/installed-smoke-result.json)

## Nested configs and antialiasing

The settings config moved to `HologramD3D11\Settings`. Its Rainmeter state section moved with it, retaining its screen position and activation state. The updated panel and renderer passed the independent movement, unload and reconnect checks. [Nested lifecycle](../build/nested-panel-194908856/probe-result.json)

Off, SSAA, CMAA2, 4× MSAA, FXAA and TAA rendered over both dark and light backgrounds. Every AA mode changed edge pixels and preserved the measured alpha of the overlapping translucent materials. TAA issued eight frames per settled view and then stopped presenting. The large-window check switched among the modes in a 3072×2160 overlay, migrated v5 settings and measured the reversed drag direction. [AA pixels and settling](../build/aa-smoke-195018450/probe-result.json) and [large-window check](../build/aa-stress-195232450/aa-stress-result.json)

The installed Rainmeter executable opened both nested skins and selected MSAA, CMAA2 and TAA through the native menu. It kept the model visible after the settings skin unloaded. See [the crash investigation](rainmeter-crash.md) for the RTSS exclusion and verification of the DXGI entry point.

## Alpha hit testing, automatic window size and render scale

The renderer passes ordinary mouse input to the desktop. Win32 SendInput verified ordinary clicks through the rendered model and modified clicks through its transparent area. Shift drag orbited the model and Ctrl drag/wheel moved and resized it when started on visible pixels. The alpha mask is downsampled and uses a small coverage threshold. The window follows the oriented rest-pose bounds and remains stable through orbit and animation. [Desktop input result](../build/alpha-input-223332202/placement-result.json)

The Camera tab now has one longest-side slider. The Utilities panel size is independent and survived restart. The Light tab caps each direct light and the environment at 3×. Render scale is limited to 0.25×–1× and MSAA was removed. Off, SSAA, CMAA2, FXAA and TAA passed the composition check. All 14 library models produced visible desktop pixels on their first load. The installed Rainmeter executable mapped the new DLL, reopened its settings skin, kept the model visible on settings unload and unmapped the DLL when both skins were unloaded. [Panel controls](../build/viewport-ui-223642920/viewport-ui-result.json) · [AA and transparency](../build/viewport-final-223809476-aa/probe-result.json) · [Library](../build/viewport-final-223809476-library/probe-result.json) · [Installed smoke](../build/viewport-installed-smoke-1gjug1ss/installed-smoke.json)

A copy of the active user's v6 settings migrated to v7 with the same model, clip, environment, and placement offsets. The 142 DIP long side was preserved, manual zoom reset to auto framing, and the previous 2× render scale was clamped to 1×. [Settings migration](../build/viewport-migration-ajp73z66/migration-result.json)

The old render scale reduced scene shading resolution but left the fullscreen tone-map and premultiplication pass, plus the composition swap chain, at the physical window size. SSAA also doubled the scene dimensions independently when within the surface budget. The new render scale reduces both the scene and composition buffers. DXGI maps the composition buffer back to the window dimensions. Automatic window aspect reduces unused margins, and the pixel shader skips shading work for disabled lights and lookups for absent optional maps. [DXGI composition matrix](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_3/nf-dxgi1_3-idxgiswapchain2-setmatrixtransform)

Matched six-second samples on the GeForce RTX 3070 Ti Laptop GPU used Routine_T5.fbx with PBR, Studio, one direct light, a 2160×1350 viewport, 0.5× render scale, AA off and a 30 FPS cap. The window dimensions were fixed for the comparison.

| Metric | Before | After |
|---|---:|---:|
| Pixels in final pass | 2160×1350 | 1080×675 |
| Median adapter utilization, spinning | 25% | 9% |
| Submitted FPS, spinning | 19.0 | 19.5 |
| Rainmeter private memory, end of spinning sample | 334 MiB | 299 MiB |
| Rainmeter CPU, percentage of one core while spinning | 2.3% | 4.9% |
| Median adapter utilization, settled | 0% | 0% |
| Presents while settled | 0 | 0 |

Utilization is for the whole adapter. Per-process GPU timings were unavailable. Submitted FPS is calculated from successful presents. Desktop update rate and Blender EEVEE comparison were outside this measurement. [Raw matched samples](../build/perf-30fps-223857679-after/matched-30fps.json)

## Render scale up to 3× and GPU pass timings

The Graphics slider and the Graphics command now accept 25–300%. A 540×540 window rendered the translucent fixture at 1620×1620 with AA off, CMAA2, FXAA and TAA. SSAA at 300% rendered 3240×3240. All cases passed light/dark background checks and stopped presenting after settling. Across the same sampled desktop grid, the sum of absolute RGB channel errors relative to 6× supersampling fell from 20,428 at 1× to 3,183 at 3× with AA off. This checks one rotated two-layer fixture. [Pixel results](../build/scale-aa-232252035/probe-result.json)

The actual panel slider reached 300%, the scene readout followed the change, and restart retained the scale. With a copy of the user's settings and Routine_T5.fbx, the installed DLL rendered 1008×2160 for a 336×720 window. At the saved 1431×3072 window size, the 4096 px limit yielded 1908×4096. [Panel and restart](../build/scale-panel-232301718/probe-result.json) · [Installed plugin](../build/scale-installed-1u4li1_6/installed.json)

Direct3D timestamps measured clip 1 of Routine_T5.fbx in a 1440×2160 window at 1×, PBR, three direct lights, environment intensity zero, and 60 submitted FPS. Each row gives two run medians in milliseconds on the RTX 3070 Ti Laptop GPU. The before build includes the same timing instrumentation. Each run sampled 198–212 frames after warm-up.

| GPU interval | Before | In-place CMAA2 |
|---|---:|---:|
| Geometry and shading | 0.580 / 0.580 | 0.581 / 0.579 |
| CMAA2 | 0.444 / 0.465 | 0.347 / 0.333 |
| Final pass | 0.112 / 0.114 | 0.108 / 0.103 |
| Total before Present | 1.137 / 1.159 | 1.035 / 1.013 |

The deferred edge pass writes directly into the scene after all source reads finish. Removing the FP16 copy saves 23.7 MiB per 1440×2160 scene and one full-surface copy per frame. GPU clocks were dynamic. These timings exclude DWM, display updates and input readback. [Before](../build/scale-gpu-232334574/timings.json) · [After](../build/scale-gpu-232349663/timings.json)

At 1431×3072, 1× and 60 FPS the same animation with CMAA2 produced whole-adapter utilization samples from 14% to 53% across two runs. Memory clocks ranged from 810 to 7001 MHz. At 0.5× and 0.25× the adapter held 210 MHz core and 405 MHz memory, with 27% and 13% utilization respectively. Resolution changes affect the pixel workload while vertex transforms and skinning still process the original meshes. A useful next experiment is lower resolution during motion followed by one high-quality redraw when animation or camera movement stops. A separate mesh LOD experiment could measure vertex processing savings at small window sizes. [Clock and utilization samples](../build/scale-gpu-232116250/timings.json)

## Native effects and viewport checks

Release x64 SHA-256 is `E2CBFD3177698FDD0C627C64C701E3885A92E37132678DC9FB3CB8D98A18E5B1`. The installed Rainmeter process reactivated both configs with Routine_T5.fbx after a v7 to v8 migration. The existing fields, selected clip and placement offsets were preserved. Adaptive resolution defaults to off and glow defaults to 1×. [Migration copy](../build/effects-state-235505060/check.json) and [installed check](../build/effects-backup-cpgmb491/installed.json)

- The translucent fixture showed 811 changed grid samples with SMAA and 486 with Progressive SSAA at 1× over the unfiltered reference. Both preserved the measured backdrop difference of 54 per RGB channel. Progressive settled in 16 frames. All seven modes passed both 1× and 3× checks. [AA pixels](../build/effects-aa-235034646/probe-result.json)
- All 14 library models presented visible pixels on the first paused frame. Routine_T5.fbx contained a red emission texture on the head material. With direct and environment lighting disabled, a 559×1200 render brightened 1,562 sampled pixels over black at 1× glow and 2,434 at 3×. [Library](../build/effects-library-235108902/probe-result.json) and [emission](../build/effects-glow-235325709/result.json)
- Win32 SendInput changed the sample crop from 442×540 to 487×622 around the same center, with pass-through on transparent pixels. Ctrl drag, pointer-anchored resize and restart passed. The elongated FBX orbit check changed the viewport from 720×240 to 376×302 around the same center. Its moving 384×320 crop used a 250×208 scene with adaptive resolution. [Desktop input](../build/effects-placement-235304108/placement-result.json) and [elongated mesh](../build/orbit-window-234847455/result.json)
- On a fixed 540×540 viewport, the ASCII display changed the occupied sample count from 50,344 to 17,422. Adaptive spin rendered at 351×351 and returned to 540×540. A fully covering opaque test window stopped presents, and uncovering resumed playback. [Display and occlusion](../build/effects-active-235127892/result.json)
- For Routine_T5.fbx the small LOD contained 53,270 triangles versus 98,914 originally. Two 480×720 unlit animation samples yielded GPU medians of 0.341 and 0.062 ms before versus 0.254 and 0.240 ms after. The variation precludes a reliable time saving estimate. [Before](../build/effects-before-235343118/result.json) and [after](../build/effects-after-235357467/result.json)
- Other isolated runs covered [panel size buttons and persistence](../build/effects-panel-235022295/probe-result.json), [model replacement](../build/effects-models-235049826/probe-result.json), [lighting](../build/effects-lighting-235055187/probe-result.json), [formats](../build/effects-formats-235104428/probe-result.json), [avatars](../build/effects-avatars-235028517/probe-result.json), [INI precedence](../build/effects-ini-policy-235106160/probe-result.json) and [two-skin unload](../build/effects-soak-235100178/probe-result.json). One monitor was active.


## 2026-12-12 · Animated ASCII and material emission

Release x64 SHA-256 `6719CBB758938D4DC501BFF25FF85D78FAA1468EEAE55E936B338060CC0B732D`. [Release DLL](../build/Release/HologramD3D11.dll) and [living-ascii license](../vendor/living-ascii/LICENSE).

- [Effects probe](../build/strand-effects-002137672/probe-result.json) measured composited samples over a dark backdrop. Movement changed 23,189 samples with a paused model. At speed zero the captures matched and there were zero additional presents. Changing source, density and glyph height altered the result independently. Vertex color changed 9,480 samples in each source mode on ColoredRibbon.glb.
- With all direct lights, IBL and Bloom at zero, increasing KHR_materials_emissive_strength from 1 to 3 increased peak red from 159 to 220 on a textured glTF. A separate uniform emitter isolates the blur footprint from the dark border of the texture. Spread 0.3 to 2.5 increased exterior red samples above the backdrop by more than four levels from 1,682 to 2,756. Disabling Bloom restored the baseline pixels.
- [Routine_T5.fbx](../build/final-emission-002301488/result.json) retained peak red 171 with lights, IBL and Bloom off. At medium quality and strength 1, the narrow and wide settings added 297 and 941 red samples above black. The size of small highlights depends on the downsampling grid and quality.
- [Flow with all seven AA options](../build/flow-aa-002313498/result.json) settled after freezing, suspended when hidden and resumed when shown. The [live profile copy](../build/strands-state-002155965/check.json) retained the original v8 fields. A paused model with moving particles at 896×1733 reused its geometry. Six late GPU timestamp intervals for the particle and composition pass were 0.73–0.81 ms. These are sample intervals, not a desktop refresh or total GPU load estimate.
- [Panel](../build/strand-panel-002030548/probe-result.json), [lighting](../build/strand-lighting-002039275/probe-result.json), [AA](../build/strand-aa-002045322/probe-result.json), [soak](../build/strand-soak-002225557/probe-result.json), [settings](../build/strand-ini-policy-002230408/probe-result.json), [avatars](../build/strand-avatars-002233936/probe-result.json), [formats](../build/strand-formats-002245614/probe-result.json) and [replacement](../build/strand-models-002239885/probe-result.json) ran in disposable Rainmeter profiles. The [14 library files](../build/strand-library-002207516/probe-result.json) all produced visible first frames in the library test. These are smoke checks, not per-material or reference-image parity tests.
- Both configs were reactivated in the running installation. The first comparison during startup differed. The [settled check](../build/strand-backup-7921z3gx/settled.json) confirmed the loaded DLL, Routine_T5.fbx and both windows. All original payload fields matched the saved backup, with only the version header and appended defaults changing.


## 2026-12-12 · Static ASCII styles and Classic

Release x64 SHA-256 `541686F4B482A63F94AAAD9F58B65F1484D9A7C6571B8F2DD655C14F7B4A4EF3`. Version 10 supersedes the moving ASCII behavior described above.

- [Pixel comparison](../build/classic-pixels-003920561/result.json) used TexturedPrism.glb with a fixed 540×540 overlay and dark backdrop. Classic at 8 px matched [the v8 grid](../build/old-classic-003715248/result.json) and Textured and Solid at 7 px matched [v9 at zero speed](../build/old-static-003721943/result.json) with zero changed RGB pixels in all three captures. This compares one fixture and viewport.
- The [effects probe](../build/classic-effects-003927368/probe-result.json) checked transparent Classic gaps, independent size, vertex colors in every style, compatibility with a v9 command containing nonzero speed, zero extra idle presents, emissive materials and Bloom. The [panel test](../build/classic-panel-003937872/probe-result.json) covered switching and persistence. [Soak](../build/classic-soak-003947319/probe-result.json) and [INI policy](../build/classic-ini-policy-003951122/probe-result.json) passed.
- Two early non-ASCII desktop samples fell outside the alpha tolerance, first with FXAA and then with SMAA at 3×. The [same suite at a different desktop position](../build/classic-aa-004050394/probe-result.json) and [a repeat at the original position](../build/classic-aa-stack-004125593/probe-result.json) passed all seven modes. The transient difference remains unexplained. No tolerance was changed.
- A [disposable copy](../build/classic-state-004108130/check.json) preserved Rossi.fbx and settled in each style. The [installed check](../build/classic-backup-e7z54mar/installed.json) verified the updated DLL, both active skins and the saved Textured selection. The retired speed field was replaced with the Classic height of 8. The other saved values were preserved.


## 2026-12-12 · Stable orbit, automatic ASCII source and silhouette picking

Release x64 SHA-256 `C1C66DF6D3BCE9E9EA90BE3792E494C504BF8B0F4D182FE26CA31E7521A3EC88`. [Installed check](../build/stable-backup-4pg8hxwf/installed.json) verified the loaded DLL, both skins, Rossi.fbx, the Classic selection and the pre-update settings.

- The [matched baseline](../build/motion-before-010023145/result.json) and [updated run](../build/motion-after-010233738/result.json) used TexturedPrism.glb in Classic, reference size 480 at 144 DPI. Ninety injected gesture updates and a separate 120°/s spin produced 46 and 40 surface changes before, two per run after. The two changes were at the boundaries of motion. The center stayed fixed and only one window size was observed during each sustained movement. Render submission p95 in this run changed from 3.44 to 0.61 ms for drag and 3.20 to 0.57 ms for spin. These are sample timings, not GPU load or desktop frame pacing. The fixed moving surface can temporarily cost more pixels.
- [Pitched spin and drag](../build/stable-orbit-010536324/probe-result.json), [Rossi orthographic with damping](../build/motion-ortho-010245313/result.json) and [a disposable copy of the active profile](../build/stable-state-010552387/check.json) also retained stable moving dimensions. Resting crops use parity matching to keep the center fixed.
- [Controlled RGB comparison](../build/stable-check-010813137/result.json) matched the original Classic and both previous static source images pixel-for-pixel at 540×540. A first capture had an uncontrolled backdrop and was excluded. [Effects](../build/stable-effects-010409878/probe-result.json) and [panel](../build/stable-panel-010421520/probe-result.json) cover Vertex color, both styles, legacy input, idle presents and the removed button.
- In the desktop placement test, both modifier hit checks passed at a confirmed glyph gap. Ordinary clicks and modified clicks outside reached the receiver. Shift drag rotated the model. The first Ctrl drag moved only 1×3 instead of 82×43 px. A covering window and active desktop input prevented a clean repeat. A [direct Win32 gesture replay](../build/stable-msg-010835401/result.json) verified translation and wheel scaling independently of the input hook. Full Ctrl drag through a gap remains unverified end to end.
- [AA](../build/stable-aa-010426653/probe-result.json), [models](../build/stable-models-010543942/probe-result.json), [soak](../build/stable-soak-010441563/probe-result.json) and [INI policy](../build/stable-ini-policy-010445878/probe-result.json) passed in separate profiles.

## Native ASCII grid, frame cap and orbit boundaries (2026-12-12)

Release x64 SHA-256 `B0F22E839DD9AA3E468CD935AC5D1661BAF0D5D67972AD795E90705B171B8667`. [Installed state](../build/nativegrid-backup-9ynxliu7/installed.json) confirms both skins, the mapped DLL, miku.fbx, Classic, Vertex color and 30 fps. The first verification script expected the English Standard label. Checking the actual localized controls and the saved state succeeded without another reload.

- [Effects](../build/nativegrid-effects-012830365/probe-result.json) used a white prism with yellow lighting. For both styles, sampled desktop RGB was neutral and identical to explicit Unlit at 100%, 50% and 25%. A 540×540 output retained two interior levels in Classic and three in Standard even with a 135×135 scene. ColoredRibbon, bloom, appearance changes and idle presentation checks passed.
- [Orbit](../build/nativegrid-orbit-012851396/probe-result.json) kept the window at (9,74), 932×932 before, during and after drag and pitched spin. The inner surface still changed twice. [Zero-delta gesture](../build/nativegrid-still-013036950/result.json) sampled every other pixel in each axis. Both styles had zero changed samples at capture and release. Tests inject Win32 gesture messages. They do not measure every compositor refresh or physical mouse input. A fixed outer buffer costs extra transparent pixels, particularly on narrow models.
- [Panel](../build/nativegrid-panel-012846149/probe-result.json) checked detents, arrow steps, endpoints and restoration of 144. [Disposable copy of the active settings](../build/nativegrid-state-013012787/check.json) recorded 10.00, 29.99 and 60.02 submissions/s for caps of 10, 30 and 60. 144 and ∞ both reached about 60 with synchronized presentation. Both still intervals had zero settled submissions. Rates use logged Present timestamps after exit because the live trace buffers writes. Higher refresh displays remain untested.
- [AA](../build/nativegrid-aa-012907593/probe-result.json), [model replacement](../build/nativegrid-models-012859167/probe-result.json), [two-skin soak](../build/nativegrid-soak-012922802/probe-result.json) and [INI policy](../build/nativegrid-ini-policy-012904847/probe-result.json) passed in separate profiles.

## ASCII backgrounds, light and spin control (2026-12-12)

Release x64 SHA-256 `AFCA5BF8641FFDF05765F9B482442050234D234FF1E647E20CB8D1D12EB7B293`. [Installed verification](../build/glyph-backup-x7g4abfh/installed.json) found the loaded module, both skins, Routine_T5.fbx and Classic with background disabled. [Disposable settings migration](../build/glyph-state-015321300/check.json) and installation preserved the version 10 fields and appended the two background flags in version 11.

- [Before](../build/glyph-before-014943038/result.json) and [after](../build/glyph-after-015215648/result.json) used a black test backdrop, 600×600 output and 75% render scale. The test rectangle was relocated after a corner check detected interference in an excluded capture. Rossi.fbx in Standard at height 7, density 1.89 with red and blue direct lights and zero IBL went from 2,501 pixels with all three channels above 35 to zero. With all lights off, 7,855 pixels with any channel above 10 became zero. The additive strand glint previously generated radiance even for black input.
- Routine_T5.fbx in Classic at height 24 with Bloom 0 and 3 changed 18 pixels in two glyphs in this pose. Before the fix a smooth overlay affected 330 pixels including the gaps. The new cell filter samples the center and quadrants. Very small lights can still vary with grid alignment. [Effects](../build/glyph-effects-015239577/probe-result.json) also checked a generated emitter, transparent gutters, backgrounds in both styles and the dark and blue-only cases.
- [Panel](../build/glyph-panel-015151523/probe-result.json) covered signed speed endpoints, 0.01 °/s, crossing zero, independent backgrounds and restart. [Orbit](../build/glyph-orbit-015259405/probe-result.json), [AA](../build/glyph-aa-015329259/probe-result.json), [soak](../build/glyph-soak-015344295/probe-result.json) and [INI policy](../build/glyph-ini-policy-015348539/probe-result.json) passed separately. Panel checks used Win32 messages.

## Standard color and small glyphs (2026-12-12)

Release x64 SHA-256 `24F64606030BDFF301171C3011D1DFC1EFAB4052CF904E0605303380CF252DAA`. [Installed verification](../build/tint-backup-ybdbruxh/installed.json) and [disposable profile](../build/tint-state-022239826/check.json) preserved the version 11 settings and the active miku.fbx model at 32 px.

- [Before](../build/tint-before-021950258/result.json) and [after](../build/tint-after-022120102/result.json) used a 600×600 black backdrop, Unlit, 50% render scale, Standard at 7 px, density 1.01, Vertex color off. Both Textured reference captures had identical hashes. The 8,785 reference pixels in fully neutral cells (minimum channel at least 30, channel range at most 3) had a mean (R+G)/2−B of 0.33. Standard changed from 8.93 to 0.31. Pixels with min(R,G)−B > 6 fell from 3,148 to 0 in that subset. These measurements do not imply identical luminance or detail across display modes.
- [Effects](../build/tint-effects-022151443/probe-result.json) checked neutral material channels, small glyph visibility, command clamping and earlier lighting cases. [Panel](../build/tint-panel-022216718/probe-result.json) checked both 2–32 px sliders and [orbit](../build/tint-orbit-022222027/probe-result.json) checked gesture and spin bounds. Both modes also displayed miku.fbx at 2 through 8 and 32 px. At 2 px the Standard cell target uses up to 2 bytes per output pixel. Its actual size and both strand targets count toward the working surface budget.

## Pixel fonts and integer scaling (2026-12-12)

Release x64 SHA-256 `9A590F0361959CD090A5DF06CB25B228C8D439DDABFC3F1B902291B25996BCD6`. The [installed check](../build/fonts-backup-21hlpqw_/installed.json) verified the mapped module, miku.fbx, both skins, four font entries, the absence of the old slider and version 12 migration. The old 2 px size was preserved. [Disposable copy](../build/fonts-state-023403973/check.json) exercised both styles and all four fonts with Pixel-perfect on and off.

- [Effects](../build/fonts-effects-023252781/probe-result.json) checked four distinct glyph patterns for both modes at 2×, 3× and 4×. On a white unlit surface with transparent gaps, all ink samples in each scaled block agreed across the 144×144 desktop test region at 25% scene scale. The short ASCII command and legacy density and speed forms matched. This covers native composition sizes, excluding Windows scaling above the 4096 px output cap.
- [Panel](../build/fonts-panel-023333447/probe-result.json) checked both slider ranges, snapping and restoration, independent choices, restart and reset. The first run inspected a hidden font combo while Textured was active. The test now enables ASCII before checking the saved Classic selection. [Orbit](../build/fonts-orbit-023224162/probe-result.json), [INI policy](../build/fonts-ini-policy-023231880/probe-result.json) and [two-skin soak](../build/fonts-soak-023234608/probe-result.json) also passed.

## Scene-driven Standard ASCII (2026-12-12)

Release x64 SHA-256 `76658703D6197108888739C479B56C791E16B52DEF8AA57E73F8F8DBC2409D18`. The [installed check](../build/cells-backup-95i3ev8c/installed.json) verified the mapped DLL, both skins, miku.fbx and unchanged v12 settings. Classic was selected at installation.

- [Before](../build/cells-before-024014094/result.json) and [final](../build/cells-final-024309017/result.json) used fresh Rainmeter profiles with the same 600×600 output, 50% scene resolution, Unlit, 30 fps and a dark backdrop. Across a flat 210×210 patch, comparisons displaced by one glyph pitch found 15,621, 31,154 and 30,992 mismatches at heights 2, 7 and 14 respectively. All three reached zero after removing the procedural geometry and its two targets. At 2 px the final patch retains two levels for ink and background. The miku.fbx Classic control patch at 8 px had identical RGB hashes.
- The median final GPU stage over the last 45 timing records on stationary miku.fbx, Standard Solid at 2 px with continuous redraw, changed from 0.478 to 0.090 ms. This is one local stage measurement, not end-to-end frame time or GPU utilization.
- [Effects](../build/cells-effects-024320365/probe-result.json) checks exact flat-patch repetition for both source modes, including the 2 px gap, plus lighting, Bloom, backgrounds, fonts and Pixel-perfect. [Orbit](../build/cells-orbit-024218963/probe-result.json) passed after the geometry removal, before the final 2 px mask refinement.

## Direct startup and Blender live preview (2026-12-12)

Release x64 SHA-256 4840BC8D6DE219AD227FB149EBDEE69D2A542A33ABB5C88BEB003749342B7A05. The [installed check](../build/blend-backup-2_syqxxd/installed.json) verified the mapped DLL, the render window bounds and byte-identical settings after Rainmeter restored Routine_T5.fbx. The settings skin remained unloaded. Blender tests used a disposable Rainmeter profile.

Run `python tests/probe.py <fresh-profile> --blend` with Blender on PATH. The [Blender test](../build/blend-blend-155413317/probe-result.json) used Blender 5.2.5 LTS (5f2fd03c4701) with a packed image, animation and Unicode path. The probe measured red (255,0,0) and green (0,255,0) at the composited center, checked a save from Blender after editing Principled BSDF Base Color, tested rapid replacement, invalid saves, deletion and recovery, switch and unload cancellation, and observed zero extra presents in a settled one-second interval. Changing only the viewport display color in an earlier fixture left the exported GLB base color gray. The final fixture edits the shader input. The [trace](../build/blend-blend-155413317/Skins/HologramD3D11/@Resources/render.csv) contains no probe presents before the initial or restored model. Successful Blender conversions plus native import took 1.14–1.26 seconds for this small fixture, excluding polling and debounce.

[Fresh diagnostic cube](../build/cube-blend-155431785/probe-result.json), [model loading](../build/models-blend-155435149/probe-result.json), [panel](../build/panel-blend-155440481/probe-result.json), [INI policy](../build/ini-policy-blend-155446054/probe-result.json), [orbit](../build/orbit-blend-155448577/probe-result.json), [two-skin soak](../build/soak-blend-155456081/probe-result.json) and [14 local reference files](../build/references-blend-155516571/probe-result.json) passed. The reference check detects visible pixel changes and does not establish material fidelity.

## Per-renderer fullscreen pause (2026-12-12)

Release x64 SHA-256 DFD79552284B7CBB3DC72AD247588757D5911ECD7DC70D9AA5C5749975B355B1. The [installation check](../build/fullscreen-backup-c30yi488/installed.json) verified the deployed file and unchanged settings. The live Rainmeter process had no skin windows or mapped plugin at replacement. It was left in that state.

Run python tests/probe.py PROFILE --fullscreen on a fresh profile with the primary monitor unobstructed. The test brings up two brief Win32 popups. Add --activate-test-window to permit a guarded click inside the fixture if Windows denies foreground activation. The partly offscreen 480×480 overlay uses SkinnedRibbon, a 60 fps cap and 12 degrees per second spin. The second interval uses manual Pause with continuous drawing enabled. Frame counts come from the plugin trace. They measure successful submissions, not desktop refreshes or GPU utilization.

- The [previous DLL](../build/fullscreen-before-185008667/fullscreen.json) submitted 60 and 59 frames during the two one-second foreground intervals. The active application reclaimed focus during repeat tests. An [intermediate trace](../build/fullscreen-after-185102447/Skins/HologramD3D11/@Resources/render.csv) recorded a 643 ms gap with unchanged clip time, but the foreground assertion failed. Final release runs also lost focus, so there is no complete real-foreground measurement for the new DLL.
- An [isolated detector check](../build/coverage-check/result.json) supplied the foreground HWND explicitly to the final detection code. It recognized borderless and no-redirection windows, rejected a transparent window and did not suspend for an inactive or windowed no-redirection fixture. The no-redirection test exercises window classification without an actual game swap chain.
- In a [disposable Rainmeter build](../build/fullscreen-simulated-185608544/fullscreen.json), only the foreground lookup was replaced with the test HWND. Both covered intervals showed zero presents. Clip time was 1.8614081 seconds on either side of the pause. Resizing the foreground fixture restored drawing and manual pause remained effective. This instrumented DLL was not installed.
- [Models](../build/models-fullscreen-185351351/probe-result.json), [orbit](../build/orbit-fullscreen-185356805/probe-result.json) and [two-skin soak](../build/soak-fullscreen-185404425/probe-result.json) passed with the release DLL. One physical monitor was available.

## Maximized windows and desktop stacking (2026-12-12)

Release x64 SHA-256 D4546C6D9BCBE22EE5FD3BB81D7F7849823519CA0EA18E17598B147A63AA881A. The previous test checked the focused client against the entire monitor. A maximized Chromium client measured 2560×1438 on a 2560×1440 display. The owned presentation popup could also remain above the browser after the render anchor moved down to the desktop. The release follows the anchor, checks maximized outer frames against monitor work areas and allows another app to take focus. Full-size composition tool windows such as XamlExplorerHostIslandWindow are excluded after a failed resume test.

- With the same saved Routine_T5.fbx settings, 2888×2887 canvas and 30 fps cap, the [prior DLL](../build/maximized-prior-194625266/measured.json) submitted 95 frames in 3.172 s and the [release](../build/maximized-release-194632065/measured.json) submitted zero in 2.024 s. A smaller Explorer window had focus during both samples. No GPU engine registered a positive whole percentage in the two release samples. The test used normal desktop stacking without a foreground override.
- [Maximized regression](../build/maximized-retest-194603787/probe-result.json) runs with python tests/probe.py PROFILE --maximized. A partly offscreen test widget stayed visible to Windows but stopped submitting frames behind two real maximized Win32 windows without focusing them. Ordinary and no-redirection cases resumed with 27 and 28 frames in about 450 ms. The clip position matched across the pause. Manual pause persisted.
- [Installed check](../build/maximized-backup-lgmvvuag/installed.json) verified the mapped DLL, byte-identical settings, unchanged bounds and seven skin windows in the same Rainmeter process. Windows GPU Engine counters for the busiest copy engine dropped from 31% and 30% to zero in three samples. Another 3D engine stayed at 1%. These are short whole-process readings on one display. The data omits engines reporting zero and percentages across engines are not additive.
- [Transparency and input](../build/cube-maximized-194645722/probe-result.json), [model loading](../build/models-maximized-194737236/probe-result.json), [orbit](../build/orbit-maximized-194742594/probe-result.json), [panel](../build/panel-maximized-194750083/probe-result.json) and [two skins](../build/soak-maximized-194755588/probe-result.json) passed. One earlier disposable profile loaded the default illustro layout instead of the test skin. The model check used a fresh profile.

## Per-renderer GPU selection (2026-12-12)

Release x64 SHA-256 5296E06065A6345B370DBA0D1A089284544D81B06099A3E36C0A3BC7CA3CC9D0. The [installed check](../build/gpu-backup-wf7rg5dm/installed.json) verified the mapped DLL, Intel Iris Xe as the active D3D11 adapter, unchanged window bounds, seven skin windows and identical v12 settings fields after v13 migration. The settings skin returned to its unloaded state.

Run python tests/probe.py PROFILE --gpu in a fresh test profile. The [GPU test](../build/gpu-gpu-195804891/probe-result.json) exercised both adapter choices, Auto, Studio lighting, clip and paused pose preservation, resumed desktop pixel changes, switching while hidden, direct startup on Intel and fallback with an unavailable saved ID. Actual hardware removal was not tested.

[Routine_T5.fbx comparison](../build/gpu-comparison-195855484/gpu-comparison.json) used the same user settings, 30 fps cap, 2018×3991 scene and one CPU model load. The default RTX 3070 Ti Laptop GPU submitted 145 frames in 4.824 s (30.06 fps). Iris Xe submitted 80 in 2.669 s (29.97 fps). The median sum of the three instrumented GPU stages was 2.282 ms and 7.207 ms respectively. Paused Intel submitted zero frames in 2.463 s. These are submissions and GPU timestamps, not observed desktop updates. Three whole-percent Windows engine samples by PID showed Intel 3D at 17–18% and no positive NVIDIA readings during the Intel interval. Only positive readings are stored. No laptop power or battery measurements were available. Lower discrete GPU use does not establish lower system energy consumption.

[Transparency](../build/cube-gpu-195924666/probe-result.json), [model loading](../build/models-gpu-195928036/probe-result.json), [panel](../build/panel-gpu-200001529/probe-result.json), [INI policy](../build/ini-policy-gpu-200008673/probe-result.json), [maximized pause](../build/maximized-gpu-200012223/probe-result.json), [lighting](../build/lighting-gpu-200022249/probe-result.json) and [two skins](../build/soak-gpu-200028471/probe-result.json) passed. Two initial disposable profiles opened the default illustro layout instead of the test skin. The GPU and panel tests used fresh profiles.
