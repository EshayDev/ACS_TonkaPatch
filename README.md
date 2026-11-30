# ACS_TonkaPatch

**TonkaPatch** is an ASI plugin for Assassin's Creed Syndicate that can:
- Fix the startup crash on CPUs with more than 24 threads.
- Spread threads the engine piles onto core 0 across the other cores.
- Restrict the game to a custom CPU affinity mask.
- Raise the process priority, disable power throttling, and set a 1 ms timer resolution.
- Run cloth physics at the render framerate.
- Replace the framerate limit with a configurable cap or remove it.
- Switch borderless to flip-model presentation for VRR and uncapped framerates.
- Replace TXAA with NVIDIA DLAA.
- Fix stretched rendering at ultrawide resolutions.
- Hide odd-ratio resolutions that cause black bars.
- Disable camera smoothing.
- Fix the DxDiag startup freeze.
- Fix the London Drift perk above 70fps.
- Hold A to boost the carriage instead of mashing it.
- Stop Secrets of London music box tunes playing after loads and fast travel.
- Restore Xbox impulse trigger rumble.
- Show PlayStation prompts for the DualShock 4 v2 and force a button prompt style.
- Unlock every installed language.
- Hide the Gold Edition XP boost timer.
- Skip the online services wait when Uplay is offline.

## Configuration
Open **`ACS_TonkaPatch.ini`** to adjust settings.

## Building

Requires Visual Studio 2026 with the C++ and Clang (ClangCL) components.

```powershell
cmake --preset windows-x64-release
cmake --build --preset windows-x64-release
```

## Acknowledgements

- [PlayDay](https://github.com/playday3008) for [PatchFix](https://github.com/playday3008/PatchFix).
- [DevourerPi](https://github.com/DevourerPi) for [ProcessorOptimizer](https://github.com/DevourerPi/ProcessorOptimizer).
- [jkriegshauser](https://github.com/jkriegshauser) for [CpuLimiter](https://github.com/jkriegshauser/CpuLimiter/tree/ac_syndicate).
- [dakaaa](https://www.nexusmods.com/assassinscreedsyndicate/users/57535971) for [ACSFixes](https://www.nexusmods.com/assassinscreedsyndicate/mods/211).
- [lnx00](https://github.com/lnx00) for [game-patches](https://github.com/lnx00/game-patches).
- [ThirteenAG](https://github.com/ThirteenAG) for [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader) and [Hooking.Patterns](https://github.com/ThirteenAG/Hooking.Patterns).
- [cursey](https://github.com/cursey) for [safetyhook](https://github.com/cursey/safetyhook).
- [metayeti](https://github.com/metayeti) for [mINI](https://github.com/metayeti/mINI).
- [gabime](https://github.com/gabime) for [spdlog](https://github.com/gabime/spdlog).