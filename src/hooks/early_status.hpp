#pragma once

#include <cstdint>

#include <array>
#include <optional>
#include <string_view>

#include "registry/config_base.hpp"
#include "registry/hook_traits.hpp"

#include "game/addresses.hpp"

// The CPU limiter and cloth override are armed from DllMain (see early.hpp) and
// configured by [CPU] MaxCores and [Cloth Physics] Enabled. These registry
// entries exist only to report their state once the logger is running.
namespace game {
    struct CpuLimiterHook {};
    struct ClothPhysicsHook {};
} // namespace game

namespace hooks {
    template<>
    struct HookTraits<game::CpuLimiterHook> {
        using Addrs        = game::Addresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name = "CpuLimiter";
        static constexpr std::string_view section = "CPU Core Limit";

        static constexpr auto required_patterns = std::array<PatternField, 0> {};
        static constexpr auto optional_patterns = std::array<PatternField, 0> {};

        using Config = empty_config;

        static auto install(const Addrs &addrs) -> bool;
    };

    template<>
    struct HookTraits<game::ClothPhysicsHook> {
        using Addrs        = game::Addresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name = "ClothPhysics";
        static constexpr std::string_view section = "Cloth Physics Framerate";

        static constexpr auto required_patterns = std::array<PatternField, 0> {};
        static constexpr auto optional_patterns = std::array<PatternField, 0> {};

        using Config = empty_config;

        static auto install(const Addrs &addrs) -> bool;
    };
} // namespace hooks
