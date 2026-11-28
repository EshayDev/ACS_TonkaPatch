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

namespace game {
    struct CameraSmoothingHook {};
} // namespace game

namespace hooks {
    template<>
    struct HookTraits<game::CameraSmoothingHook> {
        using Addrs        = game::Addresses;
        using PatternField = std::optional<std::uintptr_t> Addrs::*;

        static constexpr std::string_view name = "CameraSmoothing";
        static constexpr std::string_view section = "Disable Camera Smoothing";

        static constexpr auto required_patterns = std::array<PatternField, 1> {
            &Addrs::camera_smoothing_jnz,
        };
        static constexpr auto optional_patterns = std::array<PatternField, 0> {};

        struct Config : config_base<Config> {
            ini_field<bool> disable {"Disable Camera Smoothing", "Enabled", true};

            static constexpr std::size_t field_count = 1;
            static constexpr auto        field_ptrs  = std::tuple {&Config::disable};
        };

        static void on_reload(const Config &cfg);
        static auto install(const Addrs &addrs) -> bool;
    };
} // namespace hooks
