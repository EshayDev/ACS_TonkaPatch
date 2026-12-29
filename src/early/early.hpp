#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>

#include <Windows.h>

// Hooks on Windows APIs that have to be live before the game's own startup code
// runs: the game counts CPUs and reads AC.ini long before VMProtect finishes
// unpacking, which is when the pattern-based hooks install. These are therefore
// armed straight from DllMain, from settings read there, and the logger (which
// only starts later) is told what happened through the counters below.
namespace early {
    struct CpuLimiterState {
        bool          configured   = false; // [CPU] MaxCores > 0
        bool          armed        = false; // hooks installed
        unsigned      system_cpus  = 0;     // logical processors actually present
        unsigned      limit        = 0;     // what the game is told
        unsigned      hooks_ok     = 0;
        unsigned      hooks_failed = 0;
        std::uint64_t mask         = 0;
    };

    struct ClothState {
        bool                       configured = false; // [Cloth Physics] Enabled
        bool                       armed      = false;
        unsigned                   hooks_ok   = 0;
        std::atomic<std::uint32_t> ini_reads {0}; // any profile read of AC.ini
        std::atomic<std::uint32_t> overrides {0}; // FlexibleMotionSimulationFPS reads answered
    };

    struct FlipModelSettings {
        bool allow_tearing  = true;
        int  buffer_count   = 0;
        bool rebind_targets = true;
    };

    struct FlipModelState {
        bool                       configured = false; // [Flip Model] Enabled
        std::atomic<bool>          armed {false};      // factory vtable patched
        std::atomic<bool>          tearing_supported {false};
        std::atomic<std::uint32_t> chains_created {0}; // swap chains seen
        std::atomic<std::uint32_t> chains_forced {0};  // turned into flip model
    };

    // Edits to forge data applied as the game reads the files (forge_patch.cpp).
    enum class ForgePatch : std::uint8_t {
        AegisLook,      // [Aegis Simply Evie Look]
        QuickLoot,      // [Gameplay Tweaks] QuickLoot
        NoChameleonInvisibility, // [Chameleon Fix]
        NoTopHats,      // [Outfit Tweaks] NoTopHats
        NoCapes,        // [Outfit Tweaks] NoCapes
        NoKukri,        // [Outfit Tweaks] NoKukri
        HideLaunchers,  // [Outfit Tweaks] HideLaunchers
        Count,
    };

    // Shared by every patch set: the file API hooks.
    struct ForgePatchHooks {
        bool                       configured = false; // any patch set enabled
        bool                       armed      = false;
        unsigned                   hooks_ok   = 0;
        std::atomic<std::uint32_t> forge_opens {0};   // handles opened to a patched forge
        std::atomic<std::uint32_t> pending_reads {0}; // patched reads that completed asynchronously
    };

    struct ForgePatchState {
        bool                       configured = false;
        std::atomic<std::uint32_t> covering_reads {0}; // reads that overlapped one of its sites
        std::atomic<std::uint32_t> patched {0};        // of those, patched
        std::atomic<std::uint32_t> mismatched {0};     // of those, other bytes (not vanilla 1.53)
    };

    auto cpu_limiter_state() -> const CpuLimiterState &;
    auto cloth_state() -> ClothState &;
    auto flip_model_state() -> FlipModelState &;
    auto forge_patch_state(ForgePatch set) -> ForgePatchState &;
    auto forge_patch_hooks() -> const ForgePatchHooks &;

    // Called from DllMain. Each returns without side effects when disabled.
    void install_cpu_limiter(unsigned max_cores);
    void install_cloth_override();
    // Forge patches: enable the sets first, then arm the file API hooks once.
    // They patch the forges as the game reads them, before the bootstrap data loads.
    void enable_forge_patch(ForgePatch set);
    void install_forge_patches();
    // Starts a thread that patches DXGI as soon as dxgi.dll is loaded, before
    // the game creates its swap chain (which happens during the VMP unpack).
    void install_flip_model(const FlipModelSettings &settings);
} // namespace early
