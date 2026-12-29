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

// Running quickshot, from ACS Fixes by dakaaa: a quickshot fired while
// sprinting keeps the run going instead of slowing to a walk.
//
// The walk, run and quickshot states move the player through a navigation
// callback (graph callback 142) given the speed and the high-profile flag.
// While the quickshot plays with the sprint input held on normal ground, the
// callback gets the last running speed and high profile, and the "running"
// graph variable the quickshot state clears is set again. Sprint is the
// keyboard key bound in AC.ini, or the right trigger on a pad.
namespace game {
    struct RunningQuickshotHook {};
} // namespace game

namespace hooks {
    template<>
    struct HookTraits<game::RunningQuickshotHook> {
        using Addrs        = game::Addresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name    = "RunningQuickshot";
        static constexpr std::string_view section = "Running Quickshot";
        static constexpr bool             enabled_by_default = false;

        static constexpr auto required_patterns = std::array<PatternField, 5> {
            &Addrs::human_vtable_lea,
            &Addrs::human_of,
            &Addrs::nav_walk,
            &Addrs::nav_run,
            &Addrs::nav_quickshot,
        };
        static constexpr auto optional_patterns = std::array<PatternField, 0> {};

        // Switched live by `Enabled` in its section; the callbacks check the flag.
        struct Config : config_base<Config> {
            static constexpr std::size_t field_count = 0;
            static constexpr auto        field_ptrs  = std::tuple {};
        };

        static auto install(const Addrs &addrs) -> bool;
    };
} // namespace hooks
