#pragma once

#include <cstdint>

#include <array>
#include <optional>
#include <string_view>

#include "registry/config_base.hpp"
#include "registry/hook_traits.hpp"

#include "game/addresses.hpp"

// Chameleon Ability Fix by Tsukina, without repacking DataPC_14_dlc.forge: the
// fully upgraded Chameleon skill no longer makes Evie invisible when she stays
// crouched, while the skill itself stays. Evie's FX pack loses its link to the
// Chameleon effect. The patch is armed from DllMain (see early/forge_patch.cpp);
// this entry only reports what it did.
namespace game {
    struct ChameleonFixHook {};
} // namespace game

namespace hooks {
    template<>
    struct HookTraits<game::ChameleonFixHook> {
        using Addrs        = game::Addresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name               = "ChameleonFix";
        static constexpr std::string_view section            = "Chameleon Fix";
        static constexpr bool             enabled_by_default = false;

        static constexpr auto required_patterns = std::array<PatternField, 0> {};
        static constexpr auto optional_patterns = std::array<PatternField, 0> {};

        using Config = empty_config;

        static auto install(const Addrs &addrs) -> bool;
    };
} // namespace hooks
