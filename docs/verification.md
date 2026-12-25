# Verification and performance

Runs on 2026-12-11 used disposable Rainmeter 4.5.28.3936 x64 profiles. The test desktop was Windows 11 Home build 26300.9974, 2560Ã—1440 at 144 DPI and approximately 60 Hz. The power scheme was Balanced. The native adapter identified itself as an NVIDIA GeForce RTX 3070 Ti Laptop GPU. NVIDIA reported driver 621.47. The baseline runtime was WebView2 158.0.4370.61, with the supplied x64 WebView2 plugin whose SHA-256 starts with `978AA21805CC837F`.

## Rainmeter integration

All integration checks ran inside Rainmeter. The test backdrop had its own process. Win32 hit testing selected the backdrop in pass-through mode and the overlay in orbit mode. The orbit test sent a drag to the overlay's window and checked the changed desktop pixels. Physical clicks on the shell desktop were outside the automation.

| Check | Observation |
| --- | --- |
| Transparent and translucent pixels | Background RGB (24,24,24) and (224,224,224) passed through unchanged. The opaque pixel was (19,185,228) on both. The translucent strip was (117,39,18) over dark and (227,149,128) over light. |
| Geometry and lifecycle | 360Ã—360 logical units became 540Ã—540 pixels at 144 DPI. A live 240Ã—180 resize became 360Ã—270 pixels. The overlay tracked the skin's move and Normal/Stay topmost setting. Hide exposed the backdrop. Unload stopped the worker, destroyed the HWND and unmapped the DLL. Reload rendered again. |
| GLB | Textured probe, visible orbit, skinned motion, pause and resume, and named clip selection passed. A malformed GLB preserved the working scene. A three-request replacement burst selected the last request. Hidden playback and the settled static scene stopped making presents. |
| Remaining desktop coverage | Actual monitor-to-monitor DPI changes, shell desktop clicks, Rainmeter's On desktop mode behind other applications, sleep/resume and real device removal remain unverified. |

See the release DLL's [desktop run](../build/release-probe-152332182/probe-result.json) and [model run](../build/release-models-152332182/probe-result.json). A repeatable failure in a two-skin integration soak would justify evaluating a helper process. The soak should mix normal and desktop z-order, mixed-DPI moves, hide/show, refresh and unload during a model replacement. A stalled Rainmeter UI, stale overlay, or plugin that remains mapped after its last skin unloads is the trigger.

## Method

The same generated prism GLB and 540Ã—540 drawing buffer were used for the main runs. The compact and native hosts were 540Ã—540 physical pixels. The fullscreen WebView host measured 2561Ã—1440 and clipped to the 2560Ã—1440 display. The browser reported one draw call, 12 triangles, one geometry and one texture in all prism runs. Both paths used unlit base color, a front-facing camera with a 37.24Â° vertical field of view, matched fit distance, no MSAA and a 60 FPS target. Native motion orbited the camera using elapsed time. The WebView baseline rotated the object by a fixed angle per drawn frame at the 60 FPS target. The supplied browser page was copied to the disposable profiles, with the remote font request removed and timing hooks added. The skin's FileView and polling behavior remained enabled.

Each configured view settled for two seconds before a six-second idle sample. Motion warmed for one second before a six-second sample. The primary sequence was native â†’ compact â†’ fullscreen, then fullscreen â†’ compact â†’ native. The second launch reused each profile, including its browser data. Windows filesystem and driver caches were shared throughout. First visible time was measured from process launch to the first desktop sample matching the prism's color pattern. Private memory is the combined private bytes of Rainmeter and its WebView2 children. CPU is process time as a percentage of one logical CPU. The native timing is the interval between successful DXGI `Present` calls. The browser timing is the interval between WebGL render submissions.

PresentMon 2.6.1 and Windows Performance Recorder could not start an ETW trace in this session. They returned access denied and `0x80070514`, respectively. Per-process GPU engine counters were unavailable. Desktop Duplication returned `DXGI_ERROR_UNSUPPORTED`. The fallback pacing pass sampled a 96Ã—96 desktop crop using GDI and hashed it in memory. This measures changes that reached the desktop sample at its sampling rate. Per-swap-chain display attribution requires ETW. NVIDIA utilization samples cover the entire adapter, including other applications.

## Workload coverage

The rigged comparison used the default `Bend` clip of the same ribbon, a 540Ã—540 buffer and the compact browser. Startup figures for the ribbon were collected at the renderer boundary only. The empty comparison includes a transparent minimal Rainmeter skin and both WebView host sizes. Repeated Aâ†’Bâ†’A replacement was exercised as a functional check. Cold-boot caching, a render-scale sweep, sustained interactive-orbit costs, multi-monitor/DPI transitions, VRM, FBX and HDRI workloads were outside the measured comparison.

## Results

The first comparison compared the scheduled renderer build before a queue ownership cleanup. The rebuilt renderer was then run through the integration suite, desktop sampling and a second alternating comparison. The first comparison captures the observed launch variability. After the measured runs, the release added a device-loss check on swap-chain wait timeouts. Neither rebuilt native motion run reported a timeout.

| View | Initial cold / warm visible GLB | Initial idle CPU | Initial idle private MiB | Initial motion CPU | Submission interval p50 / p95 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Native | 0.67 / 0.53 s | 0.26â€“0.52% | 157.5â€“157.8 | 2.3â€“4.6% | 16.66â€“16.67 / 16.97â€“17.23 ms |
| Compact WebView | 2.39 / 2.06 s | 0.78â€“4.65% | 253.3â€“255.7 | 15.3â€“17.1% | 16.70 / 16.80 ms |
| Fullscreen WebView | 2.64 / 2.06 s | 2.84â€“11.11% | 293.4â€“295.1 | 20.7â€“28.4% | 16.70 / 16.80 ms |

| Rebuilt view | Cold / warm visible GLB | Idle CPU | Idle private MiB | Motion CPU | Submission interval p50 / p95 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Native | 0.53 / 0.41 s | 0.26% | 157.7–157.9 | 3.9–6.5% | 16.65–16.66 / 16.88–17.14 ms |
| Compact WebView | 7.24 / 1.95 s | 1.04–4.43% | 251.9–252.8 | 18.2–20.6% | 16.70 / 16.80 ms |
| Fullscreen WebView | 7.56 / 1.98 s | 0.78–2.34% | 291.8–302.3 | 21.3–21.9% | 16.70 / 16.80 ms |

Cold WebView starts varied across the two comparisons. In the later cold profiles the browser also recorded its own first model submission around seven seconds after the skin refreshed. Warm results were close to two seconds. The rebuilt native motion runs issued 360–361 successful presents during each six-second sample and had zero would-block results.

Whole-adapter idle sample ranges were 0–3% for native, 0% for compact and 0–31% for fullscreen. The median whole-adapter utilization by motion run was 7% for native, 4.5–5% for compact and 25–26% for fullscreen. These are adapter-level observations during a live desktop session. Per-process GPU cost and DWM CPU/GPU attribution remain unavailable.

| Visible crop during motion | Changed-pixel intervals | p50 / p95 | DWM confirmed-frame counter delta during sampling |
| --- | ---: | ---: | ---: |
| Native | 360 | 16.65 / 17.76 ms | 360 |
| Compact WebView | 360 | 16.66 / 17.32 ms | 360 |
| Fullscreen WebView | 358 | 16.64 / 17.57 ms | 359 |

The empty idle pass recorded 59.3 MiB for minimal Rainmeter, 157.4 MiB for the transparent native host, 246.7 MiB for compact WebView and 285.1 MiB for fullscreen WebView. The skinned motion pass recorded 16.66/17.30 ms between native successful presents and 16.70/16.80 ms between compact WebView submissions, with one textured 40-triangle primitive. The browser also allocated a skinning texture. The native renderer recorded zero idle presents in the static and paused samples.

Raw data are available for the [initial alternating comparison](../build/bench-main-151214709/summary.json), [rebuilt alternating comparison](../build/bench-final-main-151956810/summary.json), [desktop pacing](../build/bench-final-pacing-151956810/summary.json), [empty hosts](../build/bench-empty-151516481/summary.json), and [skinned models](../build/bench-rigged-151605946/summary.json).

The [release DLL's native repeat](../build/bench-release-native/summary.json) showed the prism at 0.65 s. It used 157.9 MiB and 0.52% of one logical CPU in idle, with zero presents and six 0% whole-adapter utilization samples. During motion it used 10.16% of one logical CPU and submitted 360 successful presents with 16.67/16.90 ms p50/p95. There were no would-block results.

The release DLL's SHA-256 is `D408DA621F6097A8F04F118B9D52C29465B261ACB292D0A78268A8C5517C3335`. Independent CMake build directories produced identical DLLs.

## Diagnostics

Native CSV events begin with event name, process ID and milliseconds since renderer start. The `start` record contains the QPC origin and frequency. The `present` record includes the submission count, successful present count, physical window size, CPU submission time, cumulative draw calls, active load request ID and animation time. `first_model_present` marks the first successful present for the matching model. `loaded`, `load_error`, `upload_error`, and `graphics_error` record the corresponding result. `stop` records frames submitted, successful presents, errors, draw calls and would-block presents.

The `surface` event records the window and swap-chain sizes. The last two fields of `aa` give the internal scene size. With diagnostics enabled, `gpu_ms` adds the original submission ID and three GPU timestamp intervals in milliseconds. These cover geometry and shading, CMAA2 or TAA, then reduction and composition including FXAA. Match by submission ID because the renderer polls completed queries on subsequent frames. Disjoint timestamps and incomplete samples are skipped. The measurements end before Present and exclude desktop composition and input readback.
