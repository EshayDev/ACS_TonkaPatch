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

// Eagle Vision while sprinting, from ACS Fixes by dakaaa: sprinting no longer
// switches Eagle Vision off, and the Eagle Vision button works while sprinting.
//
// The player's behaviour update (behaviour vtable slot 72) switches the
// EagleVisionManager off while sprinting. For the player only, its "on" flag
// (manager +0x50 bit 0) is hidden while that update runs and restored after.
// Meanwhile the EagleVisionComponent's "must stop" query (component vtable
// +0x238), which may run on another thread, ignores the hidden flag. The game
// also skips the Eagle Vision button while sprinting, so a press then (the key
// bound in AC.ini, or the right stick on a pad) is handled here with the
// game's own switch on/off calls.
namespace game {
    struct EagleSprintHook {};
} // namespace game

namespace hooks {
    template<>
    struct HookTraits<game::EagleSprintHook> {
        using Addrs        = game::Addresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name    = "EagleSprint";
        static constexpr std::string_view section = "Eagle Vision While Sprinting";
        static constexpr bool             enabled_by_default = false;

        static constexpr auto required_patterns = std::array<PatternField, 10> {
            &Addrs::human_vtable_lea,
            &Addrs::human_of,
            &Addrs::eagle_behaviour_update,
            &Addrs::eagle_switch_off,
            &Addrs::eagle_can_turn_on,
            &Addrs::eagle_switch_on,
            &Addrs::eagle_should_stop,
            &Addrs::eagle_manager_vtable_lea,
            &Addrs::eagle_behaviour_vtable_lea,
            &Addrs::eagle_component_vtable_lea,
        };
        static constexpr auto optional_patterns = std::array<PatternField, 0> {};

        // Switched live by `Enabled` in its section; the replacements check the flag.
        struct Config : config_base<Config> {
            static constexpr std::size_t field_count = 0;
            static constexpr auto        field_ptrs  = std::tuple {};
        };

        static auto install(const Addrs &addrs) -> bool;
    };
} // namespace hooks
