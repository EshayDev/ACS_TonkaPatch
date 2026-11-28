#pragma once

#include <cstdint>

#include <array>
#include <optional>
#include <string_view>
#include <tuple>

#include <mini/ini.h>

#include "registry/config_base.hpp"
#include "registry/hook_traits.hpp"
#include "registry/ini_field.hpp"
#include "registry/parsers.hpp"

#include "game/addresses.hpp"

namespace game {
    struct AspectRatioFixHook {};
} // namespace game

namespace hooks {
    template<>
    struct HookTraits<game::AspectRatioFixHook> {
        using Addrs        = game::Addresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name = "AspectRatioFix";
        static constexpr std::string_view section = "Ultrawide Fix";

        static constexpr auto required_patterns = std::array<PatternField, 1> {
            &Addrs::aspect_recompute,
        };
        static constexpr auto optional_patterns = std::array<PatternField, 0> {};

        struct Config : config_base<Config> {
            ini_field<float, ratio_parser> aspect_ratio {"Ultrawide Fix", "AspectRatio", 0.0F};

            static constexpr std::size_t field_count = 1;
            static constexpr auto        field_ptrs  = std::tuple {&Config::aspect_ratio};
        };

        static void on_reload(const Config &cfg);
        static auto install(const Addrs &addrs) -> bool;
    };
} // namespace hooks
