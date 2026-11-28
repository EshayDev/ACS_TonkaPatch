#pragma once

#include <cstdint>

#include <array>
#include <optional>
#include <string_view>

#include "registry/config_base.hpp"
#include "registry/hook_traits.hpp"

#include "game/addresses.hpp"

namespace game {
    struct PlatformSpecsFixHook {};
} // namespace game

namespace hooks {
    template<>
    struct HookTraits<game::PlatformSpecsFixHook> {
        using Addrs        = game::Addresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name = "PlatformSpecsFix";
        static constexpr std::string_view section = "Startup Freeze Fix";

        static constexpr auto required_patterns = std::array<PatternField, 1> {
            &Addrs::specs_enumerate_modes,
        };
        static constexpr auto optional_patterns = std::array<PatternField, 0> {};

        using Config = empty_config;

        static auto install(const Addrs &addrs) -> bool;
    };
} // namespace hooks
