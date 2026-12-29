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

// Assassinations during partial detection, from ACS Fixes by dakaaa: while an
// enemy is only partly aware of you (the detection meter filling), the attack
// button assassinates instead of starting a fight.
//
// The attack dispatcher evaluates graph condition 91 on the target through a
// callback that always answers true, and that answer makes it pick the fight.
// When the condition is asked from one of the two assassination checks, and
// the player and the target both stand on normal ground (graph variable 324
// = 5), it answers false instead, so the assassination goes ahead. The 385
// condition descriptors that use that callback are pointed at this one.
namespace game {
    struct AssassinationPriorityHook {};
} // namespace game

namespace hooks {
    template<>
    struct HookTraits<game::AssassinationPriorityHook> {
        using Addrs        = game::Addresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name    = "AssassinationPriority";
        static constexpr std::string_view section = "Assassination Priority";
        static constexpr bool             enabled_by_default = false;

        static constexpr auto required_patterns = std::array<PatternField, 6> {
            &Addrs::human_vtable_lea,
            &Addrs::human_of,
            &Addrs::condition_true,
            &Addrs::assassin_dispatch_ret,
            &Addrs::assassin_check_ret_a,
            &Addrs::assassin_check_ret_b,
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
