# ACS_TonkaPatch

**TonkaPatch** is an ASI plugin for Assassin's Creed Syndicate (2015) that can:

- Fix the startup crash on CPUs with more than 24 threads.
- Spread work concentrated on core 0 across other cores.
- Restrict the game to a custom CPU affinity mask.
- Raise the process priority, disable power throttling, and set a 1 ms timer resolution.
- Run cloth physics at the render framerate.
- Replace the framerate limit with a configurable cap or remove it.
- Switch borderless to flip-model presentation for VRR and uncapped framerates.
- Replace TXAA with NVIDIA DLAA on RTX GPUs.
- Fix stretched rendering at ultrawide resolutions.
- Hide odd-ratio resolutions that cause black bars.
- Disable camera smoothing.
- Fix the DxDiag startup freeze.
- Fix the London Drift perk above 70 FPS.
- Hold the boost button to chain carriage boosts.
- Stop stray music box tunes after loading or fast travel.
- Keep sprinting after a quickshot.
- Assassinate enemies before they fully detect you.
- Use Eagle Vision while sprinting.
- Give Aegis the Simply Evie look without changing its perks or stats.
- Reduce body looting time from 1.5 to 0.5 seconds.
- Keep Evie visible without losing the Chameleon perk.
- Hide hats, capes, kukri scabbards or gauntlet launchers independently.
- Restore Xbox impulse trigger rumble.
- Show PlayStation prompts for the DualShock 4 v2 and force a button prompt style.
- Unlock every installed language.
- Hide the Gold Edition XP boost timer.
- Skip the online services wait when Uplay is offline.

## Installation & Config

Place `ACS_TonkaPatch.asi`, `ACS_TonkaPatch.ini` and the included DLLs beside the game's executable.

Configure settings in `ACS_TonkaPatch.ini`.

## Building

Requires CMake 4.2 or newer, Git, and Visual Studio 2026 with the C++ tools, Windows SDK and Clang (ClangCL) components.

```powershell
cmake --preset windows-x64-release
cmake --build --preset windows-x64-release
```

## Acknowledgements

- [PlayDay](https://github.com/playday3008) for [PatchFix](https://github.com/playday3008/PatchFix).
- [DevourerPi](https://github.com/DevourerPi) for [ProcessorOptimizer](https://github.com/DevourerPi/ProcessorOptimizer).
- [jkriegshauser](https://github.com/jkriegshauser) for [CpuLimiter](https://github.com/jkriegshauser/CpuLimiter/tree/ac_syndicate).
- [dakaaa](https://www.nexusmods.com/assassinscreedsyndicate/users/57535971) for [ACSFixes](https://www.nexusmods.com/assassinscreedsyndicate/mods/211).
- [JohnnyBlade](https://www.nexusmods.com/profile/JohnnyBlade) for [Syndicate Gameplay Tweaks](https://www.nexusmods.com/assassinscreedsyndicate/mods/208) and [Remove Left Leg Kukri](https://www.nexusmods.com/assassinscreedsyndicate/mods/207).
- [Tsukina](https://www.nexusmods.com/profile/Tsukina2) for [Chameleon Ability Fix](https://www.nexusmods.com/assassinscreedsyndicate/mods/174).
- [Welo](https://www.nexusmods.com/profile/Ashwx) for [No Top Hats and No Capes](https://www.nexusmods.com/assassinscreedsyndicate/mods/59).
- [xmooniee](https://www.nexusmods.com/profile/xmooniee) for [Hide the Grappling Hook and Dart Launcher](https://www.nexusmods.com/assassinscreedsyndicate/mods/87).
- [lnx00](https://github.com/lnx00) for [game-patches](https://github.com/lnx00/game-patches).
- [ThirteenAG](https://github.com/ThirteenAG) for [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader) and [Hooking.Patterns](https://github.com/ThirteenAG/Hooking.Patterns).
- [cursey](https://github.com/cursey) for [safetyhook](https://github.com/cursey/safetyhook).
- [metayeti](https://github.com/metayeti) for [mINI](https://github.com/metayeti/mINI).
- [gabime](https://github.com/gabime) for [spdlog](https://github.com/gabime/spdlog).
