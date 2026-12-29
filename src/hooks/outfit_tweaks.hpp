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

// No Top Hats and No Capes by Welo, and the kukri scabbard removal, without
// repacking the DLC forges. Each is its own toggle:
//  - NoTopHats: Jacob's top hats and caps (except the Outfit01 cap and the
//    ULC Outfit10 hat, as in the mod) and Evie's Aveline hat.
//  - NoCapes: Jacob's Outfit07 and Ezio capes, and Evie's cloaks.
//  - NoKukri: the kukri scabbard on both twins' outfits.
//  - HideLaunchers: the rope launcher and dart gun on the twins' gauntlets, as
//    in Hide the Grappling Hook and Dart Launcher by xmooniee.
// The edits change the outfit build tables (see early/forge_patch.cpp) and are
// armed from DllMain, so changes take effect at the next game start; this
// entry only reports what was done.
namespace game {
    struct OutfitTweaksHook {};
} // namespace game

namespace hooks {
    template<>
    struct HookTraits<game::OutfitTweaksHook> {
        using Addrs        = game::Addresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name               = "OutfitTweaks";
        static constexpr std::string_view section            = "Outfit Tweaks";
        static constexpr bool             enabled_by_default = false;

        static constexpr auto required_patterns = std::array<PatternField, 0> {};
        static constexpr auto optional_patterns = std::array<PatternField, 0> {};

        struct Config : config_base<Config> {
            // Read in DllMain; listed here so the INI keys are known to the registry.
            ini_field<bool> no_top_hats {"Outfit Tweaks", "NoTopHats", true};
            ini_field<bool> no_capes {"Outfit Tweaks", "NoCapes", true};
            ini_field<bool> no_kukri {"Outfit Tweaks", "NoKukri", true};
            ini_field<bool> hide_launchers {"Outfit Tweaks", "HideLaunchers", true};

            static constexpr std::size_t field_count = 4;
            static constexpr auto        field_ptrs  = std::tuple {
                &Config::no_top_hats, &Config::no_capes, &Config::no_kukri, &Config::hide_launchers};
        };

        static auto install(const Addrs &addrs) -> bool;
    };
} // namespace hooks
