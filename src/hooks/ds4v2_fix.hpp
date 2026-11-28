#pragma once

#include <cstdint>

#include <array>
#include <optional>
#include <string_view>

#include "registry/config_base.hpp"
#include "registry/hook_traits.hpp"

#include "game/addresses.hpp"

namespace game {
    struct DS4v2FixHook {};
} // namespace game

namespace hooks {
    template<>
    struct HookTraits<game::DS4v2FixHook> {
        using Addrs        = game::Addresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name = "DS4v2Fix";
        static constexpr std::string_view section = "DualShock 4 v2 Fix";

        static constexpr auto required_patterns = std::array<PatternField, 1> {
            &Addrs::ds4_type_classify,
        };
        static constexpr auto optional_patterns = std::array<PatternField, 0> {};

        using Config = empty_config;

        static auto install(const Addrs &addrs) -> bool;
    };
} // namespace hooks
