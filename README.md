# ACS_TonkaPatch

**ACS_TonkaPatch** is a single ASI plugin for Assassin's Creed Syndicate (x64) that combines several community fixes. It writes **no log, journal or dump files** unless you turn them on.

- **Crash fix on CPUs with more than 24 threads.** The game sees at most `[CPU Core Limit] MaxCores` logical processors (from CpuLimiter).
- **Core 0 bottleneck fix.** Threads the engine piles onto core 0 at startup are spread out again (from ProcessorOptimizer).
- **Process tweaks.** High priority with a watchdog, EcoQoS/power throttling off, 1 ms timer resolution (from ProcessorOptimizer).
- **Smooth cloth physics.** Cloth simulates at the render frame rate. This is forced in memory; `AC.ini` is never opened or rewritten (from ACSFixes).
- **Every PatchFix fix for Syndicate:**
  - DxDiag startup freeze fix
  - DualShock 4 v2 prompts and a prompt override
  - camera smoothing toggle
  - FPS unlock/cap
  - non-standard resolution filter
  - ultrawide aspect ratio fix
  - language unlock
- **Optional logging.** A single `ACS_TonkaPatch.log` that is replaced every launch, plus an optional crash journal and crash dumps. All off by default.
- **Hot reload.** Most INI settings apply while the game is running.

## Installation

1. Install an ASI loader, such as [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader) x64 renamed to `version.dll` in the game folder. Release zips include it.
2. Copy `ACS_TonkaPatch.asi` and `ACS_TonkaPatch.ini` next to the loader, or into a `plugins` folder beside it.
3. Remove anything this replaces so nothing is applied twice:
   - `AC.Syndicate.PatchFix.asi`/`.ini`
   - ProcessorOptimizer
   - CpuLimiter
   - the cloth option of ACSFixes

## Configuration

Everything is in **`ACS_TonkaPatch.ini`**, and each key is described there. To see what the patch did, set `[Logging] Enabled = true` and read `ACS_TonkaPatch.log` next to the ASI.

## Building

Requires Visual Studio 2026 with the C++ and Clang (ClangCL) components.

```powershell
cmake --preset windows-x64-release
cmake --build --preset windows-x64-release
```

The output is `build/x64/bin/Release/ACS_TonkaPatch.asi`, with the INI copied beside it. `./create_release.ps1` builds and packages a release zip.

## Credits

- [PlayDay](https://github.com/playday3008) for [PatchFix](https://github.com/playday3008/PatchFix). This project is built on its framework and Syndicate fixes. MIT.
- [DevourerPi](https://github.com/DevourerPi) for [ProcessorOptimizer](https://github.com/DevourerPi/ProcessorOptimizer). MIT.
- [jkriegshauser](https://github.com/jkriegshauser) for [CpuLimiter](https://github.com/jkriegshauser/CpuLimiter/tree/ac_syndicate). Apache 2.0.
- ACSFixes, for the cloth physics option.
- [lnx00](https://github.com/lnx00) for [game-patches](https://github.com/lnx00/game-patches), the source of the camera smoothing fix.
- [ThirteenAG](https://github.com/ThirteenAG) for [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader) and [Hooking.Patterns](https://github.com/ThirteenAG/Hooking.Patterns).
- [cursey](https://github.com/cursey) for [safetyhook](https://github.com/cursey/safetyhook).
- [metayeti](https://github.com/metayeti) for [mINI](https://github.com/metayeti/mINI).
- [gabime](https://github.com/gabime) for [spdlog](https://github.com/gabime/spdlog).

## License

MIT, see [LICENSE](LICENSE). Third-party licenses are in [licenses/](licenses). The CPU limiter in `games/ac/syndicate/src/early/cpu_limiter.cpp` is a modified port of CpuLimiter under the Apache License 2.0. It was rewritten as in-process API hooks, and processor-group and cache filtering were added.
