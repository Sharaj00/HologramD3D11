# Rainmeter DXGI crash investigation

The Rainmeter 4.5.28.3936 crash dumps from December 11, 2026 show two groups of failures.

| Dump | Exception | Evidence |
| --- | --- | --- |
| `Rainmeter.exe.20776.dmp` and `Rainmeter.exe.25572.dmp` | `0xE0434352` in the CLR exception path | HologramD3D11 was absent from both loaded-module lists. |
| `Rainmeter.exe.18348.dmp` | `0xC0000096` at `dxgi.dll+0x39D00` | The entry point contained a jump detour. The process had loaded RTSS and HologramD3D11. |
| `Rainmeter.exe.6900.dmp` | `0xC0000005` at `dxgi.dll+0x39D00` | The same entry-point patch was present. The crashing stack contained DXGI and several addresses in RTSSHooks64.dll. |
| `Rainmeter.exe.26364.dmp` | `0xC0000005` on instruction fetch | The instruction pointer was outside the dump's loaded images. The stack led through D3D11 and Rainmeter.dll. RTSSHooks64.dll and HologramD3D11 were loaded. |

The first two native dumps captured `E9 FB 62 FE BF` at DXGI RVA `0x39D00`. The system DLL at that RVA starts with `48 89 5C 24 10`. This identifies an injected detour in the graphics path and supports excluding Rainmeter from RTSS hooks. A new per-application profile, `Profiles/Rainmeter.exe.cfg`, sets `[Hooking] EnableHooking=0`. The RTSS global profile retained its SHA-256. [RTSS per-application profile guidance](https://www.pcgamingwiki.com/wiki/RivaTuner_Statistics_Server)

In the installed Rainmeter executable running a disposable profile, the full 16 bytes at that DXGI entry point matched the on-disk DLL at startup, after 16 seconds and after active model rotation. RTSSHooks64.dll was still mapped while the entry point remained unpatched. The installed model also survived AA switching and unloading the nested settings skin. This validates removal of the observed detour and the exercised startup and rendering sequence. The older CLR failures were outside this fix, and a multi-hour soak was outside this run. [DXGI check](../build/aa-stress-195232450/rtss-detour-check.json) and [installed skin check](../build/aa-stress-195232450/installed-smoke-result.json)
