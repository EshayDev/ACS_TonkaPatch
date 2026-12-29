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

// Values from "GamePlay Settings", as in Syndicate Gameplay Tweaks by
// JohnnyBlade, without repacking DataPC.forge:
//  - QuickLoot: RequiredLootTime 1.5 -> 0.5 s.
// The mod's Big Ben timelapse cut is left out: the clip covers the mission
// load, so shortening it only showed a black screen instead.
// The patches are armed from DllMain (see early/forge_patch.cpp), so changes
// take effect at the next game start; this entry only reports what was done.
namespace game {
    struct GameplayTweaksHook {};
} // namespace game

namespace hooks {
    template<>
    struct HookTraits<game::GameplayTweaksHook> {
        using Addrs        = game::Addresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name               = "GameplayTweaks";
        static constexpr std::string_view section            = "Gameplay Tweaks";
        static constexpr bool             enabled_by_default = false;

        static constexpr auto required_patterns = std::array<PatternField, 0> {};
        static constexpr auto optional_patterns = std::array<PatternField, 0> {};

        struct Config : config_base<Config> {
            // Read in DllMain; listed here so the INI keys are known to the registry.
            ini_field<bool> quick_loot {"Gameplay Tweaks", "QuickLoot", true};

            static constexpr std::size_t field_count = 1;
            static constexpr auto        field_ptrs  = std::tuple {&Config::quick_loot};
        };

        static auto install(const Addrs &addrs) -> bool;
    };
} // namespace hooks
