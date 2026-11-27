#pragma once

#include <cstdint>

#include <array>
#include <optional>
#include <string_view>
#include <tuple>

#include "core/hooks/registry/config_base.hpp"
#include "core/hooks/registry/dep_list.hpp"
#include "core/hooks/registry/hook_traits.hpp"
#include "core/hooks/registry/ini_field.hpp"

#include "games/ac/syndicate/game_data.hpp"

// Hides the XP boost icon and timer that the Gold Edition's permanent XP boost
// keeps on screen. The boost itself stays active.
//
// The HUD manager (Game Bootstrap Settings, HUDManagerGame) holds an
// XPBoostModule whose link at +0x100 names the entity group
// ACVI_UI_HUD_XP_Booster_Timer. The known data-file fix deletes that group so
// the link resolves to nothing. This hook does the same in memory: it points
// the module's link at the engine's empty link, both for modules loaded after
// install (vtable slot 2, the class's serialize) and for any already in memory.
namespace games::ac::syndicate {
    struct XpBoostHudHook {};
} // namespace games::ac::syndicate

namespace hooks {
    template<>
    struct HookTraits<games::ac::syndicate::XpBoostHudHook> {
        using Addrs        = games::game_data<games::ac::Syndicate>::ResolvedAddresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name               = "XpBoostHud";
        static constexpr std::string_view section            = "Hide XP Boost Timer";
        static constexpr bool             enabled_by_default = true;

        using hard_deps = dep_list<>;
        using soft_deps = dep_list<>;

        // Found through the class's reflection data ("XPBoostModule"), not a code pattern.
        static constexpr auto required_patterns = std::array<PatternField, 0> {};
        static constexpr auto optional_patterns = std::array<PatternField, 0> {};

        struct Config : config_base<Config> {
            static constexpr std::size_t field_count = 0;
            static constexpr auto        field_ptrs  = std::tuple {};
        };

        static auto install(const Addrs &addrs) -> bool;
    };
} // namespace hooks
