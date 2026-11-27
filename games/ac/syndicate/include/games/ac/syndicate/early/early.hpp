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
namespace games::ac::syndicate::early {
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

    auto cpu_limiter_state() -> const CpuLimiterState &;
    auto cloth_state() -> ClothState &;
    auto flip_model_state() -> FlipModelState &;

    // Called from DllMain. Each returns without side effects when disabled.
    void install_cpu_limiter(unsigned max_cores);
    void install_cloth_override();
    // Starts a thread that patches DXGI as soon as dxgi.dll is loaded, before
    // the game creates its swap chain (which happens during the VMP unpack).
    void install_flip_model(const FlipModelSettings &settings);
} // namespace games::ac::syndicate::early
