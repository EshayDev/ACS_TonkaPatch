#pragma once

#include <cstdint>

#include <array>
#include <optional>
#include <string_view>
#include <tuple>

#include "registry/config_base.hpp"
#include "registry/hook_traits.hpp"
#include "registry/ini_field.hpp"

#include "game/addresses.hpp"

// Fixes the London Drift perk not counting drifts above ~70 FPS.
//
// Carriage physics turn the frame's position change into a velocity by
// multiplying with 1/dt, but the game clamps 1/dt to 70. Above 70 FPS the
// velocity therefore comes out too low (48% at 145 FPS). The carriage itself
// moves at the right speed, but the drift check reads this velocity and needs
// more than 10 m/s, so drifts never start and are never counted.
namespace game {
    struct CarriageVelocityFixHook {};
} // namespace game

namespace hooks {
    template<>
    struct HookTraits<game::CarriageVelocityFixHook> {
        using Addrs        = game::Addresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name    = "CarriageVelocityFix";
        static constexpr std::string_view section = "London Drift Fix";

        static constexpr auto required_patterns = std::array<PatternField, 1> {
            &Addrs::carriage_inv_dt_clamp,
        };
        static constexpr auto optional_patterns = std::array<PatternField, 0> {};

        // Switched live by `Enabled` in its section; the callback checks the flag.
        struct Config : config_base<Config> {
            static constexpr std::size_t field_count = 0;
            static constexpr auto        field_ptrs  = std::tuple {};
        };

        static auto install(const Addrs &addrs) -> bool;
    };
} // namespace hooks
