#pragma once

#include <cstdint>

#include <array>
#include <optional>
#include <string_view>

#include "registry/config_base.hpp"
#include "registry/hook_traits.hpp"

#include "game/addresses.hpp"

// Makes Evie's Aegis outfit (Secrets of London) look like her Simply Evie
// outfit while keeping the Aegis stats and perks. The patch is armed from
// DllMain (see early/aegis_look.cpp); this entry only reports what it did.
namespace game {
    struct AegisLookHook {};
} // namespace game

namespace hooks {
    template<>
    struct HookTraits<game::AegisLookHook> {
        using Addrs        = game::Addresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name               = "AegisLook";
        static constexpr std::string_view section            = "Aegis Simply Evie Look";
        static constexpr bool             enabled_by_default = false;

        static constexpr auto required_patterns = std::array<PatternField, 0> {};
        static constexpr auto optional_patterns = std::array<PatternField, 0> {};

        using Config = empty_config;

        static auto install(const Addrs &addrs) -> bool;
    };
} // namespace hooks
